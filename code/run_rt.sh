#!/bin/bash
# Готовит ПК к замеру, запускает обмен и возвращает настройки ПК обратно.
#   sudo ./run_rt.sh 1 192.168.1.11
#   sudo ./run_rt.sh server 192.168.1.10
# Аргументы те же, что у isis_node. Одно ядро отдаётся обмену и прерываниям сетевой карты,
# всё остальное переезжает на другие ядра. Изменения временные: после выхода или перезагрузки их нет.

cd "$(dirname "$0")" || exit 1
warn() { echo "  ! $*"; }
die() { echo "$*" >&2; exit 1; }

[ "$(id -u)" = 0 ] || die "Нужны права root: sudo ./run_rt.sh $*"
[ -x ./isis_node ] || die "Нет файла ./isis_node. Сначала соберите программу"

address=
for argument in "$@"; do
    [[ $argument =~ ^[0-9]+(\.[0-9]+){3}$ ]] && address=$argument
done
nic=$(ip -o -4 addr show | awk -v ip="$address" '{split($4, a, "/"); if (a[1] == ip) {print $2; exit}}')
[ -n "$nic" ] || die "На этом ПК нет адреса '$address'. Адреса показывает команда: ip -br -4 addr"

# --- Возврат настроек: каждое изменение кладёт в undo команду, которая его отменит ---
undo=()
restore() {
    local command
    for command in "${undo[@]}"; do eval "$command" 2>/dev/null; done
    undo=()
    echo "Настройки ПК возвращены"
}
trap restore EXIT
trap 'exit 1' TERM HUP
trap : INT  # Ctrl+C завершает программу, а скрипт после неё возвращает настройки

# set_file файл новое_значение [старое_значение]
set_file() {
    local old=${3-$(cat "$1" 2>/dev/null)}
    { echo "$2" > "$1"; } 2>/dev/null || return 1
    undo=("echo '$old' > '$1'" "${undo[@]}")
}

# --- Выбор ядра ---
cpus=/sys/devices/system/cpu
expand() { # "0-2,5" -> "0 1 2 5"
    local part
    for part in ${1//,/ }; do seq -s ' ' "${part%-*}" "${part#*-}"; done | xargs
}
# Самое быстрое ядро, а среди одинаковых последнее: первые обычно заняты системой.
online=$(expand "$(cat $cpus/online)")
cpu=0 best=-1
for n in $online; do
    speed=$(cat $cpus/cpu"$n"/cpufreq/cpuinfo_max_freq 2>/dev/null || echo 0)
    if (( speed >= best )); then best=$speed cpu=$n; fi
done
[ "$(wc -w <<< "$online")" -ge 2 ] || die "Нужно хотя бы 2 ядра"
# На процессорах с Hyper-Threading вторую половину ядра тоже оставляем свободной.
pair=" $(expand "$(cat $cpus/cpu"$cpu"/topology/thread_siblings_list)") "
others=
for n in $online; do [[ $pair == *" $n "* ]] || others+=" $n"; done
if [ -z "$others" ]; then for n in $online; do [ "$n" = "$cpu" ] || others+=" $n"; done; fi
others=$(xargs <<< "$others")
others_list=${others// /,}

driver=$(basename "$(readlink -f /sys/class/net/"$nic"/device/driver)" 2>/dev/null)
echo "Ядро Linux $(uname -r), $(sed -n 's/^model name[^:]*: //p' /proc/cpuinfo | head -1)"
echo "Обмен: ядро $cpu. Остальная система: ядра $others_list. Сетевая карта: $nic ($driver)"

# --- Освобождение ядра ---
# Выключение и включение ядра уводит с него таймеры, в том числе служебные таймеры сетевых драйверов.
if [ -w $cpus/cpu"$cpu"/online ] && { echo 0 > $cpus/cpu"$cpu"/online; } 2>/dev/null; then
    sleep 0.3
    echo 1 > $cpus/cpu"$cpu"/online
    sleep 0.3
fi
[ "$(cat $cpus/cpu"$cpu"/online 2>/dev/null || echo 1)" = 1 ] || die "Ядро $cpu не включилось обратно, перезагрузите ПК"

# Процессор работает на полной частоте и не засыпает глубоко, шина PCIe не уходит в экономию.
for file in $cpus/cpufreq/policy*/scaling_governor; do
    [ -e "$file" ] && { set_file "$file" performance || warn "не включилась полная частота: $file"; }
done
if { exec {latency}<> /dev/cpu_dma_latency; } 2>/dev/null; then
    printf '\x02\x00\x00\x00' >&"$latency"  # ограничение действует, пока файл открыт
else
    warn "не удалось запретить глубокий сон процессора"
fi
aspm=/sys/module/pcie_aspm/parameters/policy
[ -w $aspm ] && set_file $aspm performance "$(sed 's/.*\[\(.*\)\].*/\1/' $aspm)"

# Прерывания сетевой карты - на ядро обмена, остальные - на другие ядра.
if systemctl is-active --quiet irqbalance 2>/dev/null; then
    systemctl stop irqbalance && undo=("systemctl start irqbalance" "${undo[@]}")
fi
device=$(readlink -f /sys/class/net/"$nic"/device)
nic_irqs=" $(ls "$device"/msi_irqs "$device"/../msi_irqs 2>/dev/null | grep -E '^[0-9]+$' | xargs) "
[ "$nic_irqs" = "  " ] && nic_irqs=" $(cat "$device"/irq 2>/dev/null) "
moved=
for directory in /proc/irq/[0-9]*; do
    irq=${directory##*/}
    if [[ $nic_irqs == *" $irq "* ]]; then
        set_file "$directory"/smp_affinity_list "$cpu" && moved+=" $irq"
    else
        set_file "$directory"/smp_affinity_list "$others_list"
    fi
done
[ -n "$moved" ] && echo "Прерывания сетевой карты:$moved -> ядро $cpu" || warn "не удалось перенести прерывания сетевой карты"

# Фоновые задачи самого ядра Linux (запись на диск и другие) - тоже на другие ядра.
mask=0
for n in $others; do (( n < 32 )) && (( mask |= 1 << n )); done
(( mask )) && set_file /sys/devices/virtual/workqueue/cpumask "$(printf '%x' $mask)"

# Сетевая карта сообщает о каждом пакете сразу, а не копит их ради экономии прерываний.
for name in napi_defer_hard_irqs gro_flush_timeout; do
    [ -w /sys/class/net/"$nic"/$name ] && set_file /sys/class/net/"$nic"/$name 0
done
if command -v ethtool > /dev/null; then
    current=$(ethtool -c "$nic" 2>/dev/null)
    grep -q 'Adaptive RX: on' <<< "$current" && ethtool -C "$nic" adaptive-rx off 2>/dev/null &&
        undo=("ethtool -C $nic adaptive-rx on" "${undo[@]}")
    for name in rx-usecs tx-usecs; do
        value=$(sed -n "s/^$name:[[:space:]]*\([0-9]\+\).*/\1/p" <<< "$current")
        [ "${value:-0}" = 0 ] && continue
        if ethtool -C "$nic" $name 0 2>/dev/null; then
            undo=("ethtool -C $nic $name $value" "${undo[@]}")
            echo "Задержка прерываний $name: было $value, стало 0"
        else
            warn "карта не дала изменить $name (сейчас $value)"
        fi
    done
else
    warn "нет программы ethtool, задержка прерываний карты не изменена (sudo apt install ethtool)"
fi

# --- Запуск ---
ulimit -l unlimited
export ISIS_CPU=$cpu
uid=${SUDO_UID:-0} gid=${SUDO_GID:-0}  # сам обмен идёт от обычного пользователя, CSV принадлежат ему же
if [ -e /sys/fs/cgroup/cgroup.controllers ] && [ -d /run/systemd/system ]; then
    for unit in init.scope system.slice user.slice machine.slice; do
        [ -d /sys/fs/cgroup/$unit ] || continue
        undo=("systemctl set-property --runtime $unit AllowedCPUs=" "${undo[@]}")
        systemctl set-property --runtime $unit AllowedCPUs="$others_list" || warn "$unit остался на всех ядрах"
    done
    # Приоритет не повышаем: соперников на ядре нет, а служебным потокам Linux, которые принимают пакеты, он мешает.
    systemd-run --scope --quiet --slice=isis.slice --uid="$uid" --gid="$gid" \
        -p AllowedCPUs="$others_list,$cpu" ./isis_node "$@"
else
    warn "нет systemd с cgroup v2, другие программы могут занимать ядро обмена"
    nice -n -20 setpriv --reuid="$uid" --regid="$gid" --clear-groups ./isis_node "$@"
fi
