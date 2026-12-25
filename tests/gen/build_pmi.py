# -*- coding: utf-8 -*-
# Собирает ПМИ (docx) и tests.md из content.py. Запуск: python build_pmi.py
# title.docx - титульный лист и стили.
import re
from pathlib import Path

import docx
from docx.enum.text import WD_ALIGN_PARAGRAPH as AL
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Mm, Pt

from content import NOTE, REQUIREMENTS, TESTS

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
WRAP = 41  # символов Courier New 8 пт в колонке «Действия»

doc = docx.Document(HERE / "title.docx")
style = {s.style_id: s for s in doc.styles}


def nb(s):
    s = re.sub(r"(?<=\d) (?=\d{3}(?!\d))", "\u00a0", s)
    s = re.sub(r"(?<=\d) (?=(мкс|мс|с|Мбит/с|Гбит/с|КБ|байта|байт|минут|ПК|узлов|ядер|ядрами|%)(?!\w))", "\u00a0", s)
    s = s.replace("N − 1", "N\u00a0−\u00a01").replace("п. ", "п.\u00a0")
    return re.sub(r"(Таблица|таблице|раздел) (?=\d)", lambda m: m[1] + "\u00a0", s)


def wrap(line):
    """Делит команду на строки до WRAP символов со знаком \\ в конце; кавычки и <...> не рвутся."""
    indent = line[:len(line) - len(line.lstrip())]
    words = re.findall(r"(?:'[^']*'|\"[^\"]*\"|<[^<>]*>|\S)+", line)
    joined = []
    for w in words:
        if joined and joined[-1] in ("-o", "-c", "-ex", ">", "-p"):
            joined[-1] += " " + w
        else:
            joined.append(w)
    out, cur = [], indent
    for w in joined:
        if cur.strip() and len(cur) + 1 + len(w) > WRAP - 2:
            out.append(cur + " \\")
            cur = indent + "  " + w
        else:
            cur = cur + (" " if cur.strip() else "") + w
    return out + [cur]


def P(text):
    return doc.add_paragraph(nb(text))


def h1(text):
    doc.add_paragraph(text, style=style["1"])


def h2(text):
    doc.add_paragraph(text, style=style["21"])


def caption(text):
    p = P(text)
    p.alignment = AL.LEFT
    f = p.paragraph_format
    f.first_line_indent = 0
    f.keep_with_next = True
    f.space_before = Pt(6)


def line(cell, text, size=12, bold=False, center=False, font=None, first=False, before=0):
    p = cell.paragraphs[0] if first else cell.add_paragraph()
    f = p.paragraph_format
    f.first_line_indent = 0
    f.line_spacing = 1.0
    f.space_before = Pt(before)
    p.alignment = AL.CENTER if center else AL.LEFT
    r = p.add_run(text)
    r.font.size = Pt(size)
    r.bold = bold or None
    if font:
        r.font.name = font
        for a in ("w:cs", "w:eastAsia"):
            r._r.get_or_add_rPr().get_or_add_rFonts().set(qn(a), font)
        r._r.get_or_add_rPr().append(OxmlElement("w:noProof"))


def table(widths, head):
    t = doc.add_table(rows=0, cols=len(widths))
    t.style = style["a3"]
    t.autofit = False
    for g, w in zip(t._tbl.tblGrid.findall(qn("w:gridCol")), widths):
        g.set(qn("w:w"), str(int(w * 56.7)))

    def add(header=False):
        row = t.add_row()
        pr = row._tr.get_or_add_trPr()
        pr.append(OxmlElement("w:cantSplit"))
        if header:
            pr.append(OxmlElement("w:tblHeader"))
        for c, w in zip(row.cells, widths):
            c.width = Mm(w)
        return row.cells
    for c, text in zip(add(True), head):
        line(c, text, bold=True, center=True, first=True)
    return add


# ---------------------------------------------------------------- ПМИ
h1("1 Объект испытаний")
P("Объект испытаний — программный прототип информационной системы ИСИС, исполняемый файл isis_node, версия от 14.12.2026 (размер пакета PACKET_SIZE = 1024 байта).")
P("Область применения — обмен данными «все со всеми» между компьютерами под управлением Linux, объединёнными сетью Ethernet 1 Гбит/с, и измерение времени обмена.")
P("Обмен идёт раундами по UDP multicast (адрес группы 239.10.0.1, порт 5000). Сервер (ID 0) начинает раунд и отправляет пакет группе. Клиент отправляет свой пакет, как только получит пакет узла с предыдущим ID. Раунд завершён, когда сервер получил пакеты всех клиентов. Недостающие пакеты сервер ждёт 10 мс, затем считает потерянными и начинает следующий раунд.")
P("Состав программы:")
for s in ("exchange.cpp — обмен между узлами;", "timing.cpp — запись CSV и статистика;", "config.cpp, config.h — чтение файла настроек;",
          "isis.conf — настройки, одинаковые на всех ПК;", "run_rt.sh — подготовка ПК к замеру, запуск и возврат настроек;",
          "analyze.py, histogram.py — статистика и гистограммы по файлам CSV;", "fuzz/fuzz_config.cpp — фаззинг-тест разбора настроек;",
          "README.md — руководство по настройке и запуску."):
    P("– " + s)

h1("2 Цель испытаний")
P("Цель испытаний — проверить, что программа соответствует требованиям технического задания и задания ПЗ-3:")
for s in ("выполняет обмен «все со всеми» быстрее 200 мкс в течение 10 минут;", "теряет не более 1 пакета на 100 000 и продолжает работу при потерях и отключении узла;",
          "измеряет время обмена, сохраняет результаты каждого раунда и позволяет построить гистограммы;",
          "читает настройки из файла и сообщает об ошибках в нём;", "при аварийном завершении оставляет core-файл, пригодный для анализа."):
    P("– " + s)

h1("3 Требования к программе")
P("Проверяемые требования, их источники и номера тестов приведены в таблице 1.")
caption("Таблица 1 — Требования к программе")
add = table([10, 105, 26, 24], ["№", "Требование", "Источник", "Тесты"])
for i, (text, src, tests) in enumerate(REQUIREMENTS, 1):
    for c, v in zip(add(), (str(i), text, src, tests)):
        line(c, nb(v), first=True)
p = P("Примечание — " + NOTE)
p.paragraph_format.space_before = Pt(6)
p.paragraph_format.line_spacing = 1.0
for r in p.runs:
    r.font.size = Pt(12)

h1("4 Состав и порядок испытаний")
h2("4.1 Средства испытаний")
P("Стенд состоит из трёх ПК, соединённых коммутатором Ethernet 1 Гбит/с: ПК0 — сервер, ПК1 и ПК2 — клиенты. На каждом ПК установлена ОС семейства Linux.")
P("Программные средства: компилятор g++ с поддержкой C++17, утилита ethtool, компилятор clang с libFuzzer (Т5), отладчик gdb (Т6), Python 3 с библиотеками pandas и matplotlib (Т10).")
h2("4.2 Порядок испытаний")
P("Испытания проводятся в порядке номеров: подготовка (Т1, Т2), тесты на одном ПК (Т3–Т6), тесты на стенде (Т7–Т13). Если Т1 или Т2 не пройден, следующие тесты не проводятся. В сетевых тестах клиенты запускаются раньше сервера.")
P("Профиль нагрузки для замера времени: все узлы стенда, пакет 1024 байта, раунды без пауз, длительность 600 с.")
P("Команды выполняются в папке code. Обозначения: <IP> — собственный адрес ПК, <интерфейс> — имя его сетевого интерфейса (их показывает команда ip -br -4 addr).")
P("Испытания считаются пройденными, если во всех тестах получен ожидаемый результат.")
h2("4.3 Перечень испытаний")
P("Действия и ожидаемые результаты приведены в таблице 2. Знак «\\» в конце строки означает продолжение команды.")
caption("Таблица 2 — Перечень испытаний")
add = table([12, 31, 75, 47], ["№", "Тест", "Действия", "Ожидаемый результат"])
for t in TESTS:
    c = add()
    line(c[0], t["id"], 11, first=True)
    line(c[1], nb(t["name"]), 11, first=True)
    line(c[1], nb(f"Требования: {t['req']}"), 10, before=4)
    line(c[1], nb(f"Где: {t['where']}"), 10, before=2)
    for i, (text, cmd) in enumerate(t["steps"], 1):
        line(c[2], nb(f"{i}) {text}"), 11, first=i == 1, before=0 if i == 1 else 4)
        for s in (cmd or "").split("\n") if cmd else []:
            for part in wrap(s):
                line(c[2], part, 8, font="Courier New")
    for i, text in enumerate(t["expected"]):
        end = "." if i == len(t["expected"]) - 1 else ";"
        line(c[3], nb("– " + text + end), 11, first=i == 0, before=0 if i == 0 else 2)

out = ROOT / "ПМИ_ИСИС_ГОСТ_19.301.docx"
doc.save(out)
print("Готово:", out)


# ---------------------------------------------------------------- tests.md
def esc(s):
    return re.sub(r"([\\*_<>$#`\[\]~^|'\"])", r"\\\1", nb(s))


m = ["---", "title: Тесты программного прототипа ИСИС", "subtitle: Приложение к программе и методике испытаний",
     "author: Пивоваров М.П., Ломброзов А.В., гр. М3О-312БВ-24", "lang: ru", "---", "",
     "# Общие сведения", "",
     nb("Стенд: ПК0 — сервер (ID 0), ПК1 и ПК2 — клиенты (ID 1 и 2), коммутатор Ethernet 1 Гбит/с. Размер пакета — 1024 байта."), "",
     "Обозначения в командах:", "",
     "- `<IP>` — собственный адрес ПК, `<интерфейс>` — имя его сетевого интерфейса, их показывает `ip -br -4 addr`;",
     "- `<IP ПК0>`, `<IP ПК1>`, `<IP ПК2>` — адреса сервера и клиентов.", "",
     "Команды выполняются в папке `code`. Тесты проводятся по порядку номеров. Если Т1 или Т2 не пройден, следующие тесты не проводятся. "
     "В сетевых тестах клиенты запускаются раньше сервера.", "",
     "# Требования", "", ": Требования к программе", "",
     "| № | Требование | Источник | Тесты |", "|----|" + "-" * 58 + "|" + "-" * 16 + "|" + "-" * 14 + "|"]
m += [f"| {i} | {esc(a)} | {esc(b)} | {c} |" for i, (a, b, c) in enumerate(REQUIREMENTS, 1)]
m += ["", "Примечание — " + esc(NOTE), "", "# Перечень тестов", "", ": Перечень тестов", "",
      "| Тест | Название | Где выполняется | Требования |", "|-------|" + "-" * 42 + "|" + "-" * 28 + "|" + "-" * 15 + "|"]
m += [f"| {t['id']} | {esc(t['name'])} | {esc(t['where'])} | {t['req']} |" for t in TESTS]
m += ["", "# Описание тестов", ""]
for t in TESTS:
    m += [f"## {t['id']}. {esc(t['name'])}", "", f"**Где выполняется:** {esc(t['where'])}. **Проверяемые требования:** {t['req']}.", "", "**Действия**", ""]
    for i, (text, cmd) in enumerate(t["steps"], 1):
        m += [f"{i}. {esc(text)}", ""]
        if cmd:
            m += ["   ```bash"] + ["   " + s for s in cmd.split("\n")] + ["   ```", ""]
    m += ["**Ожидаемый результат**", ""]
    m += [f"- {esc(s)}" + ("." if i == len(t["expected"]) else ";") for i, s in enumerate(t["expected"], 1)]
    m += [""]
md = HERE.parent / "tests.md"
md.write_text("\n".join(m), encoding="utf-8", newline="\n")
print("Готово:", md)
