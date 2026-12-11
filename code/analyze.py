"""Статистика и гистограмма времени обмена по CSV-файлу узла.

Запуск: python analyze.py node0.csv [node1.csv node2.csv ...] [порог_мкс]
Считается первый файл. Остальные (с других ПК из того же прогона) нужны, чтобы понять,
какой ПК притормозил в медленных раундах. Рядом с CSV появится <имя>_hist.png.
"""
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

files = [Path(a) for a in sys.argv[1:] if a.endswith(".csv")] or [Path("node0.csv")]
numbers = [float(a) for a in sys.argv[1:] if not a.endswith(".csv")]
path, others = files[0], files[1:]
limit_us = numbers[0] if numbers else 200.0

df = pd.read_csv(path, sep=";")
nodes = [c for c in df.columns if c.startswith("node")]
complete = df[df["lost"] == 0]
ex = complete["exchange_ns"].to_numpy(dtype=np.float64) / 1000.0  # мкс

rounds = len(df)
ok = int((ex <= limit_us).sum())
over = len(ex) - ok
print(f"Файл: {path.name}, узлов: {len(nodes)}")
print(f"Раундов: {rounds} (с {df['round'].iloc[0]} по {df['round'].iloc[-1]})")
print(f"Полных раундов: {len(ex)}, с потерями: {rounds - len(ex)}, потеряно пакетов: {int(df['lost'].sum())}")
print(f"Уложились в {limit_us:g} мкс: {ok} ({ok / len(ex) * 100:.4f}%), не уложились: {over} ({over / len(ex) * 100:.4f}%)")
print(f"Суммарное время обмена во всех полных раундах: {ex.sum() / 1e6:.1f} с")
q = np.percentile(ex, [50, 90, 99, 99.9, 99.99])
print(f"Время обмена, мкс: min {ex.min():.1f}, avg {ex.mean():.1f}, max {ex.max():.1f}, ско {ex.std():.1f}")
print(f"Перцентили, мкс: 50% {q[0]:.1f}, 90% {q[1]:.1f}, 99% {q[2]:.1f}, 99.9% {q[3]:.1f}, 99.99% {q[4]:.1f}")
for bound in (300, 500, 1000, 5000):
    print(f"  дольше {bound} мкс: {int((ex > bound).sum())}")
print("По столбцам узлов (мкс от начала раунда, полные раунды):")
for c in nodes:
    v = complete[c].to_numpy(dtype=np.float64) / 1000.0
    print(f"  {c}: min {v.min():.1f}, avg {v.mean():.1f}, median {np.median(v):.1f}, max {v.max():.1f}")

# Время по шагам цепочки: от пакета предыдущего узла до пакета следующего.
print("Шаги цепочки (медиана / 99%, мкс):")
for a, b in zip(nodes, nodes[1:]):
    d = (complete[b] - complete[a]).to_numpy(dtype=np.float64) / 1000.0
    print(f"  {a} -> {b}: {np.median(d):.1f} / {np.percentile(d, 99):.1f}")

# stall_ns - самая длинная пауза самой программы за раунд. Обычно это единицы микросекунд, длинная пауза
# значит, что задержка возникла на этом ПК, а не в сети.
if "stall_ns" in df and over > 0:
    slow = complete.loc[complete["exchange_ns"] > limit_us * 1000, ["round", "stall_ns"]]
    print(f"Кто притормозил в медленных раундах (пауза программы дольше 50 мкс), всего раундов {len(slow)}:")
    print(f"  {path.name}: {int((slow['stall_ns'] > 50_000).sum())}")
    for other in others:
        pauses = pd.read_csv(other, sep=";", usecols=["round", "stall_ns"])
        pauses = pauses[pauses["round"].isin(slow["round"])]
        print(f"  {other.name}: {int((pauses['stall_ns'] > 50_000).sum())}")

fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(14, 5))
hi = max(limit_us * 1.5, np.percentile(ex, 99.9))
ax1.hist(ex[ex <= hi], bins=200, color="#3a7bd5")
ax1.axvline(limit_us, color="red", linestyle="--", label=f"порог {limit_us:g} мкс")
ax1.set_title(f"Время обмена ({path.name}), диапазон до {hi:.0f} мкс")
ax1.set_xlabel("время обмена, мкс")
ax1.set_ylabel("число раундов")
ax1.legend()
bins = np.logspace(np.log10(max(ex.min(), 1)), np.log10(ex.max() * 1.05), 200)
ax2.hist(ex, bins=bins, color="#3a7bd5")
ax2.axvline(limit_us, color="red", linestyle="--")
ax2.set_xscale("log")
ax2.set_yscale("log")
ax2.set_title("Все раунды, логарифмические оси (видны редкие выбросы)")
ax2.set_xlabel("время обмена, мкс")
ax2.set_ylabel("число раундов")
fig.suptitle(f"Раундов: {len(ex)}, уложились в {limit_us:g} мкс: {ok / len(ex) * 100:.3f}%, "
             f"min/avg/max {ex.min():.1f}/{ex.mean():.1f}/{ex.max():.1f} мкс")
fig.tight_layout()
out = path.with_name(path.stem + "_hist.png")
fig.savefig(out, dpi=120)
print(f"Гистограмма: {out}")

# Время обмена по ходу теста: видно, в какие моменты были выбросы.
fig2, ax = plt.subplots(figsize=(14, 4))
ax.plot(complete["round"].to_numpy(), ex, ",", color="#3a7bd5")
ax.axhline(limit_us, color="red", linestyle="--")
ax.set_yscale("log")
ax.set_xlabel("номер раунда")
ax.set_ylabel("время обмена, мкс")
ax.set_title(f"Время обмена по раундам ({path.name})")
fig2.tight_layout()
out2 = path.with_name(path.stem + "_rounds.png")
fig2.savefig(out2, dpi=120)
print(f"График по раундам: {out2}")
