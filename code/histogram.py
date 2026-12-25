"""Гистограмма времени обмена с логарифмической осью Y и отдельной панелью хвоста (от порога).

Запуск: python histogram.py node0.csv [-o файл.png] [--limit 200] [--skip 5] [--note "пакет 1024 байта"]
--skip N отбрасывает первые N % раундов (разгон). По умолчанию учитываются все раунды.
"""
import argparse
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
from matplotlib.patches import Patch
from matplotlib.ticker import FuncFormatter, LogLocator, MultipleLocator

BLUE, ORANGE, RED = "#3f55b5", "#dd8452", "#c44e52"

ap = argparse.ArgumentParser()
ap.add_argument("csv", type=Path)
ap.add_argument("-o", "--out", type=Path)
ap.add_argument("--limit", type=float, default=200.0)
ap.add_argument("--skip", type=float, default=0.0)
ap.add_argument("--note", default="")
a = ap.parse_args()
limit = a.limit
out = a.out or a.csv.with_name(a.csv.stem + "_hist.png")


def num(n):
    return f"{int(n):,}".replace(",", " ")


def us(v):
    return f"{v:.3f} мкс".replace(".", ",")


def rounds_word(n):
    if n % 10 == 1 and n % 100 != 11:
        return "раунд"
    if n % 10 in (2, 3, 4) and n % 100 not in (12, 13, 14):
        return "раунда"
    return "раундов"


df = pd.read_csv(a.csv, sep=";", usecols=["exchange_ns", "lost"])
df = df.iloc[int(len(df) * a.skip / 100):]
ex = df.loc[df["lost"] == 0, "exchange_ns"].to_numpy(dtype=np.float64) / 1000.0
tail = ex[ex >= limit]

plt.rcParams["font.family"] = "DejaVu Sans"
plt.rcParams["font.size"] = 10.5
fig = plt.figure(figsize=(11, 6))
ax = fig.add_axes([0.105, 0.125, 0.62, 0.665])
ax2 = fig.add_axes([0.775, 0.125, 0.155, 0.665])

# Основная часть: столбцы по 1 мкс.
lo = min(100.0, np.floor(ex.min() / 10) * 10)
counts, edges = np.histogram(ex[ex < limit], bins=np.arange(lo, limit + 1, 1.0))
ax.bar(edges[:-1], counts, width=1.0, align="edge", color=BLUE, edgecolor="white", linewidth=0.4, zorder=2)
ax.set_yscale("log")
ax.set_ylim(0.8, counts.max() * 3)
ax.set_xlim(lo, limit)
ax.yaxis.set_major_locator(LogLocator(base=10, numticks=12))
ax.yaxis.set_major_formatter(FuncFormatter(lambda v, _: num(v)))
ax.xaxis.set_major_locator(MultipleLocator(20))
ax.set_xlabel("Задержка кругового обмена, мкс — детальный вид")
ax.set_ylabel("Количество раундов (логарифмическая шкала)")
ax.axvline(limit, color=RED, linestyle=(0, (6, 3)), linewidth=1.3, clip_on=False, zorder=3)
ax.text(limit - 1.8, 0.58, f"Порог {limit:g} мкс", color=RED, ha="right", va="center",
        transform=ax.get_xaxis_transform())

rows = [("Минимум", us(ex.min())), ("Среднее", us(ex.mean())), ("Медиана", us(np.median(ex))),
        ("99-й процентиль", us(np.percentile(ex, 99))), ("Максимум", us(ex.max())),
        (f"От {limit:g} мкс", f"{num(len(tail))} {rounds_word(len(tail))}")]
ax.text(0.965, 0.965, "\n".join(f"{k:<17}{v:>12}" for k, v in rows), transform=ax.transAxes,
        ha="right", va="top", family="DejaVu Sans Mono", fontsize=9.5, zorder=4,
        bbox=dict(boxstyle="round,pad=0.6", facecolor="white", edgecolor="#bbbbbb"))

# Хвост: раунды от порога и дольше, обычная шкала.
hi = max(limit + 50, np.ceil((tail.max() + 1) / 50) * 50) if len(tail) else limit + 50
step = (hi - limit) / 10
c2, e2 = np.histogram(tail, bins=np.arange(limit, hi + step / 2, step))
ax2.bar(e2[:-1] + step * 0.05, c2, width=step * 0.9, align="edge", color=ORANGE, zorder=2)
top = max(2.6, c2.max() * 1.3)
for x, c in zip(e2[:-1], c2):
    if c:
        ax2.text(x + step / 2, c + top * 0.07, num(c), ha="center", color="#b5562a")
if not len(tail):
    ax2.text(0.5, 0.5, f"0 раундов\nот {limit:g} мкс", transform=ax2.transAxes, ha="center", va="center",
             color="#b5562a")
ax2.set_xlim(limit, hi)
ax2.set_ylim(0, top)
ax2.xaxis.set_major_locator(MultipleLocator((hi - limit) / 2))
ax2.yaxis.tick_right()
ax2.yaxis.set_label_position("right")
ax2.yaxis.set_major_locator(MultipleLocator(max(1, round(top / 4))))
ax2.yaxis.set_major_formatter(FuncFormatter(lambda v, _: num(v) if v > 0 else ""))
ax2.set_xlabel("Задержка, мкс — хвост")
ax2.set_ylabel("Количество раундов (шкала хвоста)")

# Сетка, рамки и знаки разрыва оси.
for axis in (ax, ax2):
    axis.grid(axis="y", color="#d9d9d9", linewidth=0.8, zorder=0)
    axis.set_axisbelow(True)
    axis.spines["top"].set_visible(False)
ax.spines["right"].set_visible(False)
ax2.spines["left"].set_visible(False)
mark = dict(marker=[(-0.5, -1), (0.5, 1)], markersize=13, linestyle="none", color="#333333",
            markeredgecolor="#333333", markeredgewidth=1.3, clip_on=False, zorder=5)
ax.plot([1, 1], [0, 1], transform=ax.transAxes, **mark)
ax2.plot([0, 0], [0, 1], transform=ax2.transAxes, **mark)

fig.legend(handles=[Patch(color=BLUE, label=f"Менее {limit:g} мкс"), Patch(color=ORANGE, label=f"От {limit:g} мкс")],
           loc="lower right", bbox_to_anchor=(0.935, 0.805), framealpha=1)
fig.text(0.5, 0.955, "Гистограмма задержки кругового обмена (log Y)", ha="center", va="center", fontsize=17)
parts = [f"без первых {a.skip:g}%" if a.skip else "все раунды", f"N = {num(len(ex))}"]
if a.note:
    parts.append(a.note)
fig.text(0.5, 0.91, " · ".join(parts), ha="center", va="center", fontsize=10.5, color="#555555")

fig.savefig(out, dpi=200)
for k, v in rows:
    print(f"{k}: {v}")
print(f"Раундов: {num(len(ex))}, гистограмма: {out}")
