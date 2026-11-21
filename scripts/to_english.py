#!/usr/bin/env python3
"""Replaces known Russian UI strings in src/ with English ones and lists what is left.
Run from the project root: python3 scripts/to_english.py"""
import pathlib
import re

SRC = pathlib.Path(__file__).resolve().parent.parent / "src"

MAP = {
    "Открыть": "Open",
    "Открыть в новой вкладке": "Open in new tab",
    "Открыть в другой панели": "Open in other pane",
    "Вырезать": "Cut",
    "Копировать": "Copy",
    "Вставить": "Paste",
    "Вставить как ссылки": "Paste as symlinks",
    "Переименовать": "Rename",
    "Копировать путь": "Copy path",
    "Копировать путь папки": "Copy folder path",
    "В корзину": "Move to trash",
    "Удалить навсегда": "Delete permanently",
    "Закладка для этой папки": "Bookmark this folder",
    "Путь скопирован": "Path copied",
    "Новая папка": "New folder",
    "Отмена (Esc)": "Cancel (Esc)",
    "Введите команду…": "Type a command…",
    "Папка пуста": "Folder is empty",
    "Элементов: %1": "Items: %1",
    "Не удалось открыть изображение": "Could not open the image",
    " · анимация": " · animated",
    "Для превью видео нужен ffmpeg": "ffmpeg is required for video preview",
    "Не удалось получить кадр": "Could not get a frame",
    "Для превью архивов нужен bsdtar или 7z": "bsdtar or 7z is required for archive preview",
    "%1 · элементов: %2 · распаковано %3 · архив %4": "%1 · items: %2 · unpacked %3 · archive %4",
    "Не удалось открыть PDF": "Could not open the PDF",
    "Не удалось отрисовать PDF": "Could not render the PDF",
    "PDF · страниц: %1 · %2": "PDF · pages: %1 · %2",
    "Нет доступа": "Access denied",
    "Пустой файл": "Empty file",
    "Бинарный файл": "Binary file",
    " · показаны первые 64 kB": " · first 64 kB shown",
    "Изображение слишком большое": "Image is too large",
    "Превью PDF недоступно (нет Qt6 Pdf)": "PDF preview unavailable (Qt6 Pdf not found)",
    "Выберите файл для предпросмотра": "Select a file to preview",
    " (по размеру)": " (fit)",
    "#111315   # комментарий": "#111315   # comment",
}

CYR = re.compile(r'"[^"\n]*[А-Яа-яЁёІіЇїЄє][^"\n]*"')
files = sorted(SRC.glob("*.[ch]pp"))

for path in files:
    old = path.read_text(encoding="utf-8")
    new = old
    for ru, en in MAP.items():
        new = new.replace(f'"{ru}"', f'"{en}"')
    if new != old:
        path.write_text(new, encoding="utf-8")
        print("updated", path.name)

print("--- remaining Russian string literals ---")
for path in files:
    for no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if line.lstrip().startswith("//"):
            continue
        for m in CYR.findall(line):
            print(f"{path.name}:{no}: {m}")
