# -*- coding: utf-8 -*-
# Caja context-menu extension: "7-Zip" submenu with archive operations.
# Linux analog of the Windows 7-Zip shell extension (MATE / RED OS 8).
#
# Loaded by caja (libcaja-python) from /usr/share/caja-python/extensions.
# Each item runs the installed 7zip-gui binary with a CLI verb; the actual
# archive work goes through the system 7zz backend.
#
# Code style follows python-caja examples/submenu.py (constructor kwargs,
# tuple return, plain (window, files) signature).

import os
import subprocess
import urllib.parse

from gi.repository import Caja, GObject

LOG = open("/tmp/7zip-ext.log", "a")

APP = "/usr/bin/7zip-gui"

# (verb, label-ru, label-en, tip-ru, tip-en)
ITEMS = [
    ("extract-here", "Распаковать здесь", "Extract here",
     "Распаковать архив в текущую папку",
     "Extract the archive into the current folder"),
    ("extract-folder", "Распаковать в подпапку", "Extract to subfolder",
     "Распаковать в подпапку с именем архива",
     "Extract into a subfolder named after the archive"),
    ("extract-to", "Распаковать в...", "Extract to...",
     "Выбрать папку и распаковать архив в неё",
     "Choose a folder and extract the archive into it"),
    ("test", "Тестировать", "Test",
     "Проверить целостность архива",
     "Test the integrity of the archive"),
    ("add", "Добавить к архиву...", "Add to archive...",
     "Добавить выделенные файлы в новый архив",
     "Add the selected files to a new archive"),
    ("open", "Открыть в 7zip-gui", "Open in 7zip-gui",
     "Просмотреть архив в 7zip-gui",
     "Browse the archive in 7zip-gui"),
]


def _ui_ru():
    lang = (os.environ.get("LC_ALL") or os.environ.get("LANG") or "").lower()
    return lang.startswith("ru")


class SevenZipMenu(GObject.GObject, Caja.MenuProvider):
    """Adds a "7-Zip" submenu with archive operations to the right-click menu."""

    def __init__(self):
        pass

    def get_file_items(self, window, files):
        paths = []
        for f in files:
            p = None
            try:
                uri = str(f.get_uri())
                if uri.startswith("file://"):
                    uri = uri[len("file://"):]
                p = urllib.parse.unquote(uri)
            except Exception:
                p = None
            if p:
                paths.append(p)
        LOG.write("FILE_ITEMS paths=%r\n" % (paths,))
        LOG.flush()
        if not paths:
            return ()

        ru = _ui_ru()
        submenu = Caja.Menu()
        for verb, label_ru, label_en, tip_ru, tip_en in ITEMS:
            item = Caja.MenuItem(name="7zip-gui::" + verb,
                                 label=label_ru if ru else label_en,
                                 tip=tip_ru if ru else tip_en,
                                 icon="7zip-gui")
            item.connect("activate", self._make_handler(verb, list(paths)))
            submenu.append_item(item)

        top = Caja.MenuItem(name="7zip-gui::menu",
                            label="7-Zip",
                            tip=("Операции с архивами 7-Zip" if ru
                                 else "7-Zip archive operations"),
                            icon="7zip-gui")
        top.set_submenu(submenu)
        return (top,)

    def get_background_items(self, window, file):
        return ()

    def _make_handler(self, verb, paths):
        def handler(*_args):
            subprocess.Popen([APP, verb] + paths, start_new_session=True)
        return handler
