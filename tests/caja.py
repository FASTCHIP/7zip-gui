import runpy
import sys
from unittest.mock import patch
from gi.repository import Gio

module = runpy.run_path(sys.argv[1], run_name="init_7zip")
api = sys.argv[2] if len(sys.argv)>2 else 'Caja'
provider = module['SevenZip'+api+'Menu']()


def get(files):
    if api=='Nautilus': return provider.get_file_items(files)
    if api=='Thunarx': return provider.get_file_menu_items(None,files)
    return provider.get_file_items(None,files)


class Selection:
    def __init__(self, path):
        self.location = Gio.File.new_for_uri(path)

    def get_location(self):
        return self.location

    def is_directory(self):
        return False

    def get_uri_scheme(self):
        return self.location.get_uri_scheme()


a = Selection("file:///tmp/Тест%201.7z")
b = Selection("file:///tmp/file.txt")
remote = Selection("smb://server/file.zip")
assert not get([a, remote])
for files, count in [([a], 6), ([a,b], 1), ([b], 1)]:
    menu, = get(files)
    assert menu.props.label == "7-Zip"
    items = menu.props.menu.get_items()
    assert len(items) == count
    with patch("subprocess.Popen") as launch:
        items[0].activate()
        launch.assert_called_once_with(["/usr/bin/7zip-gui", "extract-here" if count == 6 else "add"] +
                                       [f.location.get_path() for f in files], start_new_session=True, close_fds=True)
print(api, "OK")
