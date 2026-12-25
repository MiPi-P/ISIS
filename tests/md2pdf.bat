@echo off
chcp 65001 > nul
rem Преобразует Markdown в PDF с помощью pandoc, PDF собирает typst.
rem Запуск: md2pdf.bat [файл.md]. Без аргумента берётся tests.md рядом со скриптом.
rem PDF появляется рядом с исходным файлом. Настройки оформления - в md2pdf.yaml.
setlocal
if "%~1"=="" (set "SRC=%~dp0tests.md") else (set "SRC=%~f1")
if not exist "%SRC%" (
    echo Нет файла %SRC%
    exit /b 1
)
where pandoc > nul 2>&1 || (
    echo Не найден pandoc. Установка: winget install JohnMacFarlane.Pandoc
    exit /b 1
)
where typst > nul 2>&1 || (
    echo Не найден typst. Установка: winget install Typst.Typst
    exit /b 1
)
for %%F in ("%SRC%") do (
    set "OUT=%%~dpnF.pdf"
    set "DIR=%%~dpF"
)
pandoc "%SRC%" --defaults "%~dp0md2pdf.yaml" --resource-path "%DIR%." -o "%OUT%"
if errorlevel 1 (
    echo pandoc завершился с ошибкой
    exit /b 1
)
echo Готово: %OUT%
