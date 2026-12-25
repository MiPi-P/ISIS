# -*- coding: utf-8 -*-
# Единое описание требований и тестов. Из него build_pmi.py собирает ПМИ и tests.md.
# Шаг теста: (текст, команды или None).

REQUIREMENTS = [
    ("Программа обеспечивает обмен данными каждого узла со всеми остальными узлами по сети Ethernet 1 Гбит/с", "ТЗ, п. 4.1", "Т7"),
    ("Программа поддерживает работу до 10 узлов; число узлов задаётся в файле настроек без пересборки программы", "ТЗ, п. 4.1", "Т3, Т7"),
    ("Время полного обмена «все со всеми» — менее 200 мкс в каждом раунде при непрерывной работе в течение 10 минут для профиля нагрузки из 4.2", "ТЗ, п. 4.1", "Т8"),
    ("Программа измеряет время обмена монотонным таймером и вычисляет минимальное, среднее и максимальное значения по системе и по каждому узлу; по результатам строятся гистограммы", "ТЗ, п. 4.1", "Т8, Т10"),
    ("Результаты каждого раунда сохраняются в файл, в том числе при завершении по Ctrl+C", "ТЗ, п. 4.1", "Т10, Т12"),
    ("Программа контролирует полноту обмена: потерянные пакеты учитываются, при потерях и отключении узла обмен продолжается", "ТЗ, п. 4.2", "Т9, Т11"),
    ("Потери — не более 1 пакета на 100 000 переданных пакетов", "ТЗ, п. 4.2", "Т9"),
    ("Каждый компьютер стенда имеет процессор не менее чем с 2 ядрами, сетевой интерфейс Ethernet 1 Гбит/с и ОС семейства Linux", "ТЗ, п. 4.3", "Т1"),
    ("Имеются программа и скрипты для запуска системы и сбора статистики, краткое руководство по настройке и запуску; после замера скрипт возвращает исходные настройки компьютера", "ТЗ, раздел 5", "Т2, Т7, Т13"),
    ("Настройки читаются из файла; при ошибке в файле программа сообщает номер строки и причину и не завершается аварийно", "ПЗ-3", "Т3, Т4, Т5"),
    ("При аварийном завершении формируется core-файл, по которому отладчик gdb показывает место ошибки", "ПЗ-3", "Т6"),
]

NOTE = ("Требование ТЗ к объёму данных от 1 до 50 КБ на узел реализовано для нижней границы: пакет 1 КБ. "
        "Объёмы больше 1 КБ, макет программы обработки и измерение времени обработки и полного цикла "
        "в текущей версии не реализованы. Тесты для них будут добавлены после реализации.")

TESTS = [
    dict(id="Т1", name="Проверка испытательного стенда", where="каждый ПК", req="8", steps=[
        ("Вывести число ядер, версию ОС и адреса:", "nproc\nuname -sr\nip -br -4 addr"),
        ("Проверить скорость сетевого интерфейса (Мбит/с):", "cat /sys/class/net/<интерфейс>/speed"),
        ("Проверить связь с остальными ПК:", "ping -c 3 <IP другого ПК>"),
    ], expected=["nproc выводит не менее 2", "uname выводит Linux", "скорость интерфейса — 1000",
                 "все ПК отвечают на ping без потерь"]),
    dict(id="Т2", name="Сборка программы", where="каждый ПК, папка code", req="9", steps=[
        ("Собрать программу:", "g++ -std=c++17 -O2 -Wall -Wextra -pthread exchange.cpp timing.cpp config.cpp -o isis_node"),
        ("Проверить файлы и размер пакета:", "ls isis_node run_rt.sh README.md\ngrep 'PACKET_SIZE =' exchange.cpp"),
        ("Сравнить контрольные суммы на всех ПК:", "md5sum exchange.cpp isis.conf"),
    ], expected=["сборка завершается без ошибок и предупреждений", "все три файла есть, README.md описывает настройку и запуск",
                 "PACKET_SIZE = 1024", "суммы на всех ПК одинаковы: узлы с разным размером пакета не видят друг друга"]),
    dict(id="Т3", name="Чтение файла настроек", where="один ПК", req="2, 10", steps=[
        ("Запустить узел с ID 3 при node_count = 3:", "./isis_node 3 <IP>"),
        ("Задать 4 узла в копии файла и повторить без пересборки; остановить Ctrl+C:",
         "sed 's/^node_count = 3/node_count = 4/' isis.conf > four.conf\n./isis_node -c four.conf 3 <IP>"),
        ("Запустить узел из папки без isis.conf; остановить Ctrl+C:",
         "mkdir -p empty\ncd empty\n../isis_node 1 <IP>\ncd .."),
    ], expected=["шаг 1: «Expected server or a number from 0 to 2»", "шаг 2: «Node 3 joined, node_count = 4, …»",
                 "шаг 3: «Config: isis.conf not found, using defaults», затем «Node 1 joined, node_count = 3, …»"]),
    dict(id="Т4", name="Ошибки в файле настроек", where="один ПК", req="10", steps=[
        ("Создать пять файлов с ошибками:",
         "echo 'node_count = 1' > bad1.conf\necho 'speed = 5' > bad2.conf\necho 'group = 192.168.1.1' > bad3.conf\n"
         "echo 'node_count 3' > bad4.conf\nprintf 'port = 5000\\nport = 5001\\n' > bad5.conf"),
        ("Запустить программу с каждым файлом:",
         "for n in 1 2 3 4 5; do\n  ./isis_node -c bad$n.conf server <IP>\n  echo \"код $?\"\ndone"),
    ], expected=["bad1: «line 1: node_count must be a number from 2 to 256, got '1'»", "bad2: «line 1: unknown key 'speed'»",
                 "bad3: «line 1: group must be a multicast address …»", "bad4: «line 1: expected key = value, got 'node_count 3'»",
                 "bad5: «line 2: key 'port' is repeated»", "каждый раз код 1, обмен не начинается"]),
    dict(id="Т5", name="Фаззинг-тестирование разбора настроек", where="один ПК, нужен clang", req="10", steps=[
        ("Собрать фаззер:", "clang++ -std=c++17 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined "
                            "fuzz/fuzz_config.cpp config.cpp -o fuzz_config"),
        ("Запустить на 300 с:", "mkdir -p corpus\n./fuzz_config -max_total_time=300 -max_len=4096 -dict=fuzz/config.dict "
                                 "-print_final_stats=1 corpus fuzz/seeds"),
    ], expected=["вывод заканчивается строкой «Done … runs in … second(s)» и статистикой",
                 "нет сообщений AddressSanitizer, UndefinedBehaviorSanitizer и «Нарушено»",
                 "файлы crash-*, leak-*, timeout-* не созданы"]),
    dict(id="Т6", name="Анализ аварийного завершения по core-файлу", where="один ПК, нужен gdb", req="11", steps=[
        ("Собрать отладочную версию и включить учебное падение:",
         "g++ -std=c++17 -g -O0 -pthread exchange.cpp timing.cpp config.cpp -o isis_debug\n"
         "sed 's/^crash_round = 0/crash_round = 10/' isis.conf > crash.conf"),
        ("Разрешить core-файлы, запомнив прежнюю настройку:",
         "ulimit -c unlimited\nold=$(cat /proc/sys/kernel/core_pattern)\nsudo sysctl -w kernel.core_pattern=core"),
        ("Запустить сервер и разобрать core-файл:",
         "./isis_debug -c crash.conf server <IP>\nls core*\ngdb -batch -ex bt -ex 'info locals' ./isis_debug core*"),
        ("Вернуть прежнюю настройку:", "sudo sysctl -w kernel.core_pattern=\"$old\""),
    ], expected=["программа завершается с Segmentation fault, создан core-файл",
                 "в выводе bt есть crash_out_of_bounds, begin_round (number=10) и main",
                 "info locals: size = 16, а i намного больше 16 — выход за границу массива"]),
    dict(id="Т7", name="Запуск узлов и обмен «все со всеми»", where="все ПК", req="1, 2, 9", steps=[
        ("На каждом ПК задать длительность 60 с:", "sed 's/^duration_s = 600/duration_s = 60/' isis.conf > short.conf"),
        ("На ПК1 и ПК2 запустить клиентов, дождаться joined:",
         "./isis_node -c short.conf 1 <IP ПК1>\n./isis_node -c short.conf 2 <IP ПК2>"),
        ("На ПК0 запустить сервер:", "./isis_node -c short.conf server <IP ПК0>"),
    ], expected=["на всех ПК «Node … joined, node_count = 3» и одинаковая группа", "сервер раз в секунду выводит сводку и через 60 с завершается",
                 "клиенты завершаются через 5 с: «No packets for 5 s, stopping»",
                 "в строках Total всех узлов «lost packets: 0»"]),
    dict(id="Т8", name="Время обмена при непрерывной работе 10 минут", where="все ПК", req="3, 4", steps=[
        ("На ПК1 и ПК2 запустить клиентов через скрипт:",
         "chmod +x run_rt.sh\nsudo ./run_rt.sh 1 <IP ПК1> run10_node1.csv\nsudo ./run_rt.sh 2 <IP ПК2> run10_node2.csv"),
        ("На ПК0 запустить сервер и ждать 10 минут:", "chmod +x run_rt.sh\nsudo ./run_rt.sh server <IP ПК0> run10_node0.csv"),
        ("Записать строки Total и Result сервера.", None),
    ], expected=["«Exchange on dedicated CPU …, memory locked: yes»", "в строке Total сервера «over 200 us: 0»",
                 "«Result: all … rounds within 200 us, no lost packets»"]),
    dict(id="Т9", name="Уровень потерь пакетов", where="ПК0, файл прогона Т8", req="6, 7", steps=[
        ("Посчитать долю потерь (на раунд приходится N − 1 = 2 пакета):",
         "awk -F';' 'NR>1 {r++; l+=$3} END {printf \"%d из %d, %.5f %%\\n\", l, 2*r, 100*l/(2*r)}' run10_node0.csv"),
    ], expected=["доля потерь не больше 0,001 % (1 на 100 000)", "число потерь совпадает с «lost packets» в строке Total"]),
    dict(id="Т10", name="Статистика по системе и по каждому узлу", where="ПК с Python 3, pandas и matplotlib", req="4, 5", steps=[
        ("Собрать файлы run10_node0.csv, run10_node1.csv, run10_node2.csv со всех ПК и посчитать статистику:",
         "for n in 0 1 2; do\n  python3 analyze.py run10_node$n.csv\ndone"),
        ("Построить гистограмму с порогом 200 мкс:", "python3 histogram.py run10_node0.csv -o histogram.png"),
        ("Проверить полноту файла сервера:", "wc -l run10_node0.csv"),
    ], expected=["по каждому узлу выведены min, avg, max и перцентили", "созданы файлы run10_node…_hist.png, run10_node…_rounds.png и histogram.png",
                 "строк в CSV на одну больше, чем раундов в строке Total (строка заголовка)"]),
    dict(id="Т11", name="Устойчивость к отключению узла", where="все ПК", req="6", steps=[
        ("Запустить обмен, как в Т7.", None),
        ("Через 10 с остановить клиента 2 (Ctrl+C), ещё через 10 с запустить его снова:",
         "./isis_node -c short.conf 2 <IP ПК2> node2_again.csv"),
        ("Следить за сводкой сервера.", None),
    ], expected=["после остановки клиента «lost packets» больше 0, но сервер и клиент 1 продолжают обмен",
                 "не позже чем через 2 с после запуска клиента в сводке снова «lost packets: 0»", "в node0.csv номера раундов идут без пропусков"]),
    dict(id="Т12", name="Завершение работы по Ctrl+C", where="все ПК", req="5", steps=[
        ("Запустить обмен, как в Т7, и через 10 с нажать Ctrl+C на сервере.", None),
        ("Проверить файл сервера:", "wc -l node0.csv\ntail -n 1 node0.csv | awk -F';' '{print NF}'"),
    ], expected=["сервер выводит строки Total и Result и завершается", "клиенты завершаются через 5 с и тоже выводят итоги",
                 "строк на одну больше, чем раундов в Total; в последней строке 7 столбцов"]),
    dict(id="Т13", name="Возврат настроек ПК", where="один ПК", req="9", steps=[
        ("Описать снимок настроек и сохранить его:",
         "snap() {\n  cat /sys/devices/system/cpu/cpufreq/policy*/scaling_governor\n  cat /sys/devices/virtual/workqueue/cpumask\n"
         "  systemctl is-active irqbalance\n  systemctl show -p AllowedCPUs system.slice user.slice\n  ethtool -c <интерфейс>\n}\nsnap > before.txt 2>&1"),
        ("Запустить сервер без клиентов через скрипт и дождаться завершения:", "sudo ./run_rt.sh server <IP>"),
        ("Сделать второй снимок и сравнить:", "snap > after.txt 2>&1\ndiff before.txt after.txt && echo совпадает"),
    ], expected=["сервер завершается через 5 с: «No packets for 5 s, stopping»", "скрипт выводит «Настройки ПК возвращены»",
                 "diff не находит различий, выводится «совпадает»"]),
]
