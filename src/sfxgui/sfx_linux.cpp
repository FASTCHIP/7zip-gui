// Graphical self-extractor front-end for Linux (X11 only, no toolkit).
//
// The archive is the program itself: the payload follows the executable.
// Extraction only, no automatic launch of unpacked files.

#include "sfx_charset.h"
#include "sfx_engine.h"
#include "sfx_paths.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <dirent.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <string>
#include <vector>

namespace
{
const int kWidth = 760;
const int kHeight = 420;

struct Rect
{
  int x = 0, y = 0, w = 0, h = 0;
  bool Hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

struct Labels
{
  const char *title;
  const char *archive;
  const char *dest;
  const char *browse;
  const char *password;
  const char *extract;
  const char *cancel;
  const char *close;
  const char *selectFolder;
  const char *ready;
  const char *extracting;
  const char *preparing;
  const char *done;
  const char *cancelled;
  const char *up;
  const char *codes[8];
};

Labels g_en = {
    "7zip-gui - extract files",
    "Archive:",
    "Extract to:",
    "Browse...",
    "Password:",
    "Extract",
    "Cancel",
    "Close",
    "Use this folder",
    "Ready to extract",
    "Extracting",
    "Reading archive",
    "Done",
    "Cancelled",
    "..",
    {"Empty name", "absolute path", "parent step", "unsafe character",
     "empty component", "reserved name", "too long", "refused"}};

Labels g_ru = {
    "7zip-gui - распаковка",
    "Архив:",
    "Распаковать в:",
    "Обзор...",
    "Пароль:",
    "Распаковать",
    "Отмена",
    "Закрыть",
    "Выбрать эту папку",
    "Готово к распаковке",
    "Распаковка",
    "Чтение архива",
    "Готово",
    "Отменено",
    "..",
    {"Пустое имя", "абсолютный путь", "переход вверх", "недопустимый символ",
     "пустой компонент", "зарезервированное имя", "слишком длинное", "отказ"}};

struct App;

struct App : sez7sfx::Ui
{
  Display *dpy = nullptr;
  Window win = 0;
  Pixmap back = 0;
  GC gc = nullptr;
  XFontStruct *font = nullptr;
  Colormap colormap = 0;
  unsigned long cBg = 0, cPanel = 0, cText = 0, cBorder = 0, cAccent = 0, cDim = 0;
  bool ru = false;
  int charset = sez7sfx::CharsetLatin;
  const Labels *L = &g_en;

  std::string archivePath;
  std::string archiveName;
  std::string dest;
  std::string password;
  std::string phase = "ready";
  std::string resultCode;
  std::string resultArg;
  std::string statusText;

  unsigned long long done = 0;
  unsigned long long total = 0;
  bool running = false;
  bool cancelled = false;
  bool shouldClose = false;
  bool pendingStart = false;

  int focus = 0; // 0 none, 1 destination, 2 password
  bool browsing = false;
  std::string browsePath;
  std::vector<std::string> browseEntries;
  int browseScroll = 0;

  // sez7sfx::Ui
  void SetStatus(const char *code, const std::string &arg) override;
  void Progress(unsigned long long doneBytes, unsigned long long totalBytes) override;
  void Pump() override;
  bool Cancelled() override { return cancelled; }
  bool AskPassword(std::string &out) override;

  void Open();
  void Layout(Rect &destField, Rect &browseBtn, Rect &pwField, Rect &bar,
              Rect &bExtract, Rect &bCancel, Rect &bClose, Rect &browser,
              Rect &browserSelect) const;
  void Redraw();
  void Paint();
  void Text(int x, int y, const std::string &s, bool bold = false);
  void Fill(const Rect &r, unsigned long color);
  void Framed(const Rect &r, unsigned long fill, unsigned long border);
  void Button(const Rect &r, const std::string &label, bool enabled);
  void Field(const Rect &r, const std::string &value, bool masked, bool focused);
  void DrawBrowser();
  void LoadEntries();
  void HandleEvent(XEvent &ev);
  void OnClick(int x, int y);
  void Key(unsigned long ks, const char *text, int len);
  std::string StatusLine() const;
  std::string Enc(const std::string &s) const { return sez7sfx::Encode(s, charset); }
  void Close();
};

std::string HomeDir()
{
  const char *home = getenv("HOME");
  if (!home || !*home)
  {
    const struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_dir)
      home = pw->pw_dir;
  }
  return home ? home : std::string("/tmp");
}

std::string BaseName(const std::string &path)
{
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool IsDirPath(const std::string &path)
{
  struct stat st;
  return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

void App::Open()
{
  dpy = XOpenDisplay(nullptr);
  if (!dpy)
  {
    std::fprintf(stderr, "sfx: no display; use --extract-to DIR\n");
    std::exit(3);
  }
  const int screen = DefaultScreen(dpy);
  colormap = DefaultColormap(dpy, screen);
  auto color = [&](const char *spec) {
    XColor exact, cell;
    if (!XAllocNamedColor(dpy, colormap, spec, &cell, &exact))
      return (unsigned long)0;
    return cell.pixel;
  };
  cBg = color("#f2f3f5");
  cPanel = color("#ffffff");
  cText = color("#1b1d21");
  cBorder = color("#b8bcc4");
  cAccent = color("#2f6fd0");
  cDim = color("#6b7280");

  // Core X fonts are 8-bit, so labels are drawn in the charset of the font the
  // server really has: a Unicode font wins, then an 8-bit Cyrillic one.
  struct Candidate
  {
    const char *pattern;
    int charset;
  };
  static const Candidate candidates[] = {
      {"-misc-fixed-medium-r-normal--14-130-75-75-c-70-iso10646-1", sez7sfx::CharsetUnicode},
      {"-misc-fixed-medium-r-normal--13-120-75-75-c-70-iso10646-1", sez7sfx::CharsetUnicode},
      {"-misc-fixed-*-*-*-*-*-*-*-*-*-*-iso10646-1", sez7sfx::CharsetUnicode},
      {"-misc-fixed-medium-r-semicondensed--13-120-75-75-c-60-iso8859-5", sez7sfx::CharsetIso88595},
      {"-misc-fixed-*-*-*-*-*-*-*-*-*-*-iso8859-5", sez7sfx::CharsetIso88595},
      {"-misc-fixed-medium-r-semicondensed--13-120-75-75-c-60-koi8-r", sez7sfx::CharsetKoi8R},
      {"-misc-fixed-*-*-*-*-*-*-*-*-*-*-koi8-r", sez7sfx::CharsetKoi8R},
      {"fixed", sez7sfx::CharsetLatin},
  };
  for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]) && !font; ++i)
  {
    font = XLoadQueryFont(dpy, candidates[i].pattern);
    if (font)
      charset = candidates[i].charset;
  }
  if (!font)
  {
    std::fprintf(stderr, "sfx: no usable X font\n");
    std::exit(3);
  }

  const char *lang = getenv("SEZ7_SFX_LANG");
  std::string langValue = lang && *lang ? lang : "";
  if (langValue.empty())
  {
    const char *lc = getenv("LC_ALL");
    if (!lc || !*lc)
      lc = getenv("LC_MESSAGES");
    if (!lc || !*lc)
      lc = getenv("LANG");
    langValue = lc ? lc : "";
  }
  const bool wantsRu = langValue.compare(0, 2, "ru") == 0;
  // Russian labels need a font that can draw Cyrillic; otherwise stay English
  // instead of printing question marks over the whole window.
  if (wantsRu && !sez7sfx::CharsetHasCyrillic(charset))
    std::fprintf(stderr, "sfx: no Cyrillic core font, showing English labels\n");
  ru = wantsRu && sez7sfx::CharsetHasCyrillic(charset);
  L = ru ? &g_ru : &g_en;

  back = XCreatePixmap(dpy, DefaultRootWindow(dpy), kWidth, kHeight,
                       (unsigned)DefaultDepth(dpy, screen));
  win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, kWidth, kHeight, 1,
                            cBorder, cBg);
  XStoreName(dpy, win, Enc(L->title).c_str());
  // _NET_WM_NAME carries UTF-8, so a Russian title survives the Latin-1 limit.
  XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_NAME", False),
                  XInternAtom(dpy, "UTF8_STRING", False), 8, PropModeReplace,
                  (const unsigned char *)L->title, (int)strlen(L->title));
  XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask |
                             StructureNotifyMask | PointerMotionMask);
  XMapWindow(dpy, win);
  XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
  gc = XCreateGC(dpy, win, 0, nullptr);
  XSetFont(dpy, gc, font->fid);
  XFlush(dpy);
}

void App::Close()
{
  if (back && dpy)
    XFreePixmap(dpy, back);
  if (gc && dpy)
    XFreeGC(dpy, gc);
  if (font && dpy)
    XFreeFont(dpy, font);
  if (win && dpy)
    XDestroyWindow(dpy, win);
  if (dpy)
    XCloseDisplay(dpy);
  back = 0;
  win = 0;
  dpy = nullptr;
}

void App::Layout(Rect &destField, Rect &browseBtn, Rect &pwField, Rect &bar,
                 Rect &bExtract, Rect &bCancel, Rect &bClose, Rect &browser,
                 Rect &browserSelect) const
{
  destField = {130, 96, 470, 26};
  browseBtn = {612, 96, 128, 26};
  pwField = {130, 132, 260, 26};
  bar = {20, 176, 720, 20};
  bExtract = {20, kHeight - 44, 150, 30};
  bCancel = {182, kHeight - 44, 130, 30};
  bClose = {kWidth - 150, kHeight - 44, 130, 30};
  browser = {20, 232, 720, 130};
  browserSelect = {browser.x + 10, browser.y + browser.h - 30, 190, 24};
}

void App::Fill(const Rect &r, unsigned long color)
{
  XSetForeground(dpy, gc, color);
  XFillRectangle(dpy, back, gc, r.x, r.y, (unsigned)r.w, (unsigned)r.h);
}

void App::Framed(const Rect &r, unsigned long fill, unsigned long border)
{
  Fill(r, fill);
  XSetForeground(dpy, gc, border);
  XDrawRectangle(dpy, back, gc, r.x, r.y, (unsigned)(r.w - 1), (unsigned)(r.h - 1));
}

void App::Text(int x, int y, const std::string &s, bool bold)
{
  XSetForeground(dpy, gc, cText);
  const std::string shown = Enc(s);
  const int len = (int)shown.size();
  XDrawString(dpy, back, gc, x, y, shown.c_str(), len);
  if (bold)
    XDrawString(dpy, back, gc, x + 1, y, shown.c_str(), len);
}

void App::Button(const Rect &r, const std::string &label, bool enabled)
{
  Framed(r, enabled ? cPanel : cBg, cBorder);
  const std::string shown = Enc(label);
  const int width = XTextWidth(font, shown.c_str(), (int)shown.size());
  XSetForeground(dpy, gc, enabled ? cText : cDim);
  XDrawString(dpy, back, gc, r.x + (r.w - width) / 2, r.y + (r.h + font->ascent - font->descent) / 2,
              shown.c_str(), (int)shown.size());
}

void App::Field(const Rect &r, const std::string &value, bool masked, bool focused)
{
  Framed(r, cPanel, focused ? cAccent : cBorder);
  std::string shown = masked ? std::string(value.size(), '*') : value;
  // Keep the tail visible so the cursor stays in view.
  const size_t budget = (size_t)((r.w - 12) / 7);
  if (shown.size() > budget && budget > 1)
    shown = "..." + shown.substr(shown.size() - (budget - 3));
  shown = Enc(shown);
  XSetForeground(dpy, gc, cText);
  XDrawString(dpy, back, gc, r.x + 6, r.y + (r.h + font->ascent - font->descent) / 2,
              shown.c_str(), (int)shown.size());
  if (focused)
  {
    const int width = XTextWidth(font, shown.c_str(), (int)shown.size());
    XSetForeground(dpy, gc, cAccent);
    XDrawLine(dpy, back, gc, r.x + 6 + width + 1, r.y + 5, r.x + 6 + width + 1, r.y + r.h - 6);
  }
}

std::string App::StatusLine() const
{
  if (phase == "extracting")
    return std::string(L->extracting) + " " + statusText;
  if (phase == "preparing")
    return L->preparing;
  if (phase == "done")
    return L->done;
  if (phase == "cancelled")
    return L->cancelled;
  if (phase == "error")
    return statusText.empty() ? std::string(L->codes[7]) : statusText;
  return L->ready;
}

std::string DescribeFailure(const std::string &code, const std::string &arg, bool ru)
{
  if (code == "open")
    return ru ? "Не удалось открыть архив" : "Cannot open the archive";
  if (code == "exists")
    return (ru ? "Отказ: файл уже существует: " : "Refused, target exists: ") + arg;
  if (code == "unsafe")
    return (ru ? "Отказ: недопустимое имя в архиве: " : "Refused, unsafe name: ") + arg;
  if (code == "write")
    return (ru ? "Не удалось записать: " : "Cannot write: ") + arg;
  if (code == "dest" || code == "temp")
    return ru ? "Не удалось создать каталог" : "Cannot create the folder";
  if (code == "move")
    return ru ? "Не удалось перенести файлы в каталог" : "Cannot move files into the folder";
  if (code == "empty")
    return ru ? "Архив пуст" : "The archive is empty";
  if (code == "unsupported")
    return ru ? "Метод сжатия не поддерживается" : "Unsupported compression method";
  if (code == "password")
    return ru ? "Нужен верный пароль" : "A correct password is required";
  if (code == "cleanup")
    return (ru ? "Отмена: не удалось удалить временные файлы в " : "Cancelled, temporary files left in ") + arg;
  return ru ? "Архив повреждён" : "The archive is damaged";
}

void App::LoadEntries()
{
  browseEntries.clear();
  DIR *dir = opendir(browsePath.c_str());
  if (!dir)
    return;
  std::vector<std::string> names;
  for (;;)
  {
    const struct dirent *entry = readdir(dir);
    if (!entry)
      break;
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
      continue;
    std::string full = browsePath + "/" + entry->d_name;
    if (IsDirPath(full) && entry->d_name[0] != '.')
      names.push_back(entry->d_name);
  }
  closedir(dir);
  std::sort(names.begin(), names.end());
  browseEntries.swap(names);
  if (browseScroll > (int)browseEntries.size())
    browseScroll = 0;
}

void App::DrawBrowser()
{
  Rect destField, browseBtn, pwField, bar, bExtract, bCancel, bClose, browser, bSelect;
  Layout(destField, browseBtn, pwField, bar, bExtract, bCancel, bClose, browser, bSelect);
  Framed(browser, cPanel, cBorder);
  Text(browser.x + 10, browser.y + 18, browsePath);
  const int rowHeight = 16;
  const int rows = 5;
  for (int i = 0; i < rows; i++)
  {
    const int index = browseScroll + i;
    if (index < 0 || index >= (int)browseEntries.size())
      break;
    const int y = browser.y + 34 + i * rowHeight;
    XSetForeground(dpy, gc, cText);
    const std::string label = Enc(std::string("[") + browseEntries[index] + "]");
    XDrawString(dpy, back, gc, browser.x + 16, y + 12, label.c_str(), (int)label.size());
  }
  Button(bSelect, L->selectFolder, true);
  Button({bSelect.x + 210, bSelect.y, 120, 24}, L->cancel, true);
  // Scroll hints.
  if (browseScroll > 0)
    Text(browser.x + browser.w - 60, browser.y + 18, "up");
  if (browseScroll + rows < (int)browseEntries.size())
    Text(browser.x + browser.w - 60, browser.y + 18 + 5 * rowHeight, "down");
}

void App::Paint()
{
  Fill({0, 0, kWidth, kHeight}, cBg);
  Text(20, 30, L->title, true);
  XSetForeground(dpy, gc, cBorder);
  XDrawLine(dpy, back, gc, 20, 42, kWidth - 20, 42);

  Text(20, 78, std::string(L->archive) + " " + archiveName);

  Rect destField, browseBtn, pwField, bar, bExtract, bCancel, bClose, browser, bSelect;
  Layout(destField, browseBtn, pwField, bar, bExtract, bCancel, bClose, browser, bSelect);

  Text(20, 114, L->dest);
  Field(destField, dest, false, focus == 1);
  Button(browseBtn, L->browse, !running);

  Text(20, 150, L->password);
  Field(pwField, password, true, focus == 2);
  Text(pwField.x + pwField.w + 12, 150, ru ? "(если нужен)" : "(if required)");

  Framed(bar, cPanel, cBorder);
  if (total > 0)
  {
    const double ratio = (double)done / (double)total;
    const int width = (int)((bar.w - 2) * (ratio > 1.0 ? 1.0 : ratio));
    if (width > 0)
      Fill({bar.x + 1, bar.y + 1, width, bar.h - 2}, cAccent);
  }
  else if (phase == "done")
  {
    Fill({bar.x + 1, bar.y + 1, bar.w - 2, bar.h - 2}, cAccent);
  }
  char percent[32];
  if (total > 0)
    std::snprintf(percent, sizeof(percent), "%d%%", (int)(done >= total ? 100 : (done * 100) / total));
  else
    std::snprintf(percent, sizeof(percent), "%s", phase == "done" ? "100%" : "0%");
  const int pw = XTextWidth(font, percent, (int)strlen(percent));
  XSetForeground(dpy, gc, cText);
  XDrawString(dpy, back, gc, bar.x + bar.w - pw - 8, bar.y + (bar.h + font->ascent - font->descent) / 2,
              percent, (int)strlen(percent));

  Text(20, 222, StatusLine());

  if (browsing)
    DrawBrowser();

  Button(bExtract, L->extract, !running && !dest.empty());
  Button(bCancel, L->cancel, running);
  Button(bClose, L->close, true);
}

void App::Redraw()
{
  Paint();
  XCopyArea(dpy, back, win, gc, 0, 0, kWidth, kHeight, 0, 0);
  XFlush(dpy);
}

void App::SetStatus(const char *code, const std::string &arg)
{
  if (strcmp(code, "extract") == 0)
    phase = "extracting";
  else if (strcmp(code, "prepare") == 0)
    phase = "preparing";
  statusText = arg;
  Redraw();
}

void App::Progress(unsigned long long doneBytes, unsigned long long totalBytes)
{
  done = doneBytes;
  total = totalBytes;
  Redraw();
}

void App::Pump()
{
  if (!dpy)
    return;
  while (XPending(dpy))
  {
    XEvent ev;
    XNextEvent(dpy, &ev);
    HandleEvent(ev);
  }
}

bool App::AskPassword(std::string &out)
{
  out = password;
  return !out.empty();
}

void App::OnClick(int x, int y)
{
  Rect destField, browseBtn, pwField, bar, bExtract, bCancel, bClose, browser, bSelect;
  Layout(destField, browseBtn, pwField, bar, bExtract, bCancel, bClose, browser, bSelect);

  if (browsing)
  {
    if (bSelect.Hit(x, y))
    {
      dest = browsePath;
      browsing = false;
      focus = 1;
      Redraw();
      return;
    }
    if (Rect{bSelect.x + 210, bSelect.y, 120, 24}.Hit(x, y))
    {
      browsing = false;
      Redraw();
      return;
    }
    const int rowHeight = 16;
    for (int i = 0; i < 5; i++)
    {
      const Rect row{browser.x + 10, browser.y + 34 + i * rowHeight - 12, browser.w - 20, rowHeight};
      if (!row.Hit(x, y))
        continue;
      const int index = browseScroll + i;
      if (index < 0 || index >= (int)browseEntries.size())
        return;
      browsePath += "/" + browseEntries[index];
      browseScroll = 0;
      LoadEntries();
      Redraw();
      return;
    }
    const Rect upRect{browser.x + browser.w - 64, browser.y + 4, 60, 18};
    if (upRect.Hit(x, y))
    {
      if (browsePath != "/")
      {
        const size_t slash = browsePath.find_last_of('/');
        browsePath = slash == 0 ? std::string("/") : browsePath.substr(0, slash);
        browseScroll = 0;
        LoadEntries();
        Redraw();
      }
      return;
    }
    return;
  }

  if (bExtract.Hit(x, y))
  {
    if (!dest.empty() && !running)
      pendingStart = true;
    return;
  }
  if (bCancel.Hit(x, y))
  {
    cancelled = true;
    return;
  }
  if (bClose.Hit(x, y))
  {
    shouldClose = true;
    return;
  }
  if (destField.Hit(x, y))
  {
    focus = 1;
    Redraw();
    return;
  }
  if (pwField.Hit(x, y))
  {
    focus = 2;
    Redraw();
    return;
  }
  if (browseBtn.Hit(x, y) && !running)
  {
    browsing = true;
    browsePath = dest.empty() ? HomeDir() : dest;
    if (!IsDirPath(browsePath))
      browsePath = HomeDir();
    browseScroll = 0;
    LoadEntries();
    Redraw();
  }
}

void App::Key(unsigned long ks, const char *text, int len)
{
  if (ks == XK_Escape)
  {
    if (browsing)
    {
      browsing = false;
      Redraw();
    }
    else
    {
      shouldClose = true;
    }
    return;
  }
  if (focus == 0)
    return;
  std::string &target = (focus == 1) ? dest : password;
  if (ks == XK_BackSpace || ks == XK_Delete)
  {
    if (!target.empty())
      target.erase(target.size() - 1);
  }
  else if (ks == XK_Return || ks == XK_KP_Enter)
  {
    focus = 1;
  }
  else if (len > 0 && (unsigned char)text[0] >= 0x20)
  {
    target.append(text, (size_t)len);
  }
  Redraw();
}

void App::HandleEvent(XEvent &ev)
{
  switch (ev.type)
  {
  case Expose:
    if (ev.xexpose.count == 0)
      Redraw();
    break;
  case ButtonPress:
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
    OnClick(ev.xbutton.x, ev.xbutton.y);
    break;
  case KeyPress:
  {
    char buffer[8] = {0};
    KeySym ks = 0;
    const int len = XLookupString(&ev.xkey, buffer, sizeof(buffer), &ks, nullptr);
    Key(ks, buffer, len);
    break;
  }
  default:
    break;
  }
}

struct ConsoleUi : sez7sfx::Ui
{
  unsigned long long last = 0;
  void SetStatus(const char *code, const std::string &arg) override
  {
    std::fprintf(stderr, "sfx: %s %s\n", code, arg.c_str());
  }
  void Progress(unsigned long long doneBytes, unsigned long long totalBytes) override
  {
    if (totalBytes == 0 || doneBytes == totalBytes)
      return;
    const unsigned long long step = totalBytes / 10;
    if (step == 0 || doneBytes / step != last)
    {
      last = doneBytes / step;
      std::fprintf(stderr, "sfx: %llu/%llu\n", doneBytes, totalBytes);
    }
  }
  void Pump() override {}
  bool Cancelled() override { return false; }
  bool AskPassword(std::string &out) override
  {
    out = gPassword;
    return !out.empty();
  }
  static std::string gPassword;
};

std::string ConsoleUi::gPassword;
} // namespace

int main(int argc, char **argv)
{
  std::string archivePath;
  {
    char link[4096];
    const ssize_t n = readlink("/proc/self/exe", link, sizeof(link) - 1);
    if (n > 0)
    {
      link[n] = 0;
      archivePath = link;
    }
    else if (argc > 0)
    {
      archivePath = argv[0];
    }
    else
    {
      std::fprintf(stderr, "sfx: cannot locate own executable\n");
      return 3;
    }
  }

  std::string dest;
  bool headless = false;
  bool stdinPassword = false;
  for (int i = 1; i < argc; i++)
  {
    const std::string arg = argv[i];
    if (arg == "--extract-to" && i + 1 < argc)
    {
      dest = argv[++i];
      headless = true;
    }
    else if (arg == "--password-stdin")
    {
      stdinPassword = true;
    }
    else if (arg == "--version" || arg == "-v")
    {
      std::printf("7zip-gui SFX\n");
      return 0;
    }
    else if (arg == "--help" || arg == "-h")
    {
      std::printf("Usage: %s [--extract-to DIR [--password-stdin]]\n"
                  "Without arguments a window opens; extraction only, no autorun.\n",
                  BaseName(archivePath).c_str());
      return 0;
    }
    else
    {
      std::fprintf(stderr, "sfx: unknown argument\n");
      return 3;
    }
  }

  App app;
  app.archivePath = archivePath;
  app.archiveName = BaseName(archivePath);
  {
    std::string base = app.archiveName;
    const size_t dot = base.rfind('.');
    if (dot != std::string::npos && dot > 0)
      base = base.substr(0, dot);
    app.dest = HomeDir() + "/" + base;
  }
  if (!dest.empty())
    app.dest = dest;

  if (headless)
  {
    ConsoleUi console;
    if (stdinPassword)
    {
      std::string line;
      int c;
      while ((c = std::getchar()) != EOF && c != '\n')
        line.push_back((char)c);
      ConsoleUi::gPassword = line;
    }
    const sez7sfx::Result result = sez7sfx::Extract(archivePath, app.dest, &console);
    if (result.kind == sez7sfx::Result::Ok)
    {
      std::printf("SFX_EXTRACT_OK files=%u bytes=%llu\n", result.files, result.bytes);
      return 0;
    }
    if (result.kind == sez7sfx::Result::Cancelled)
    {
      std::printf("SFX_EXTRACT_CANCELLED\n");
      return 2;
    }
    std::printf("SFX_EXTRACT_FAILED %s %s\n", result.code.c_str(), result.arg.c_str());
    return 1;
  }

  app.Open();
  sez7sfx::Result result;
  for (;;)
  {
    app.Pump();
    if (app.shouldClose)
      break;
    if (app.pendingStart)
    {
      app.pendingStart = false;
      app.running = true;
      app.cancelled = false;
      app.done = 0;
      app.total = 0;
      app.phase = "preparing";
      app.Redraw();
      result = sez7sfx::Extract(archivePath, app.dest, &app);
      app.running = false;
      if (result.kind == sez7sfx::Result::Ok)
      {
        app.phase = "done";
      }
      else if (result.kind == sez7sfx::Result::Cancelled)
      {
        app.phase = "cancelled";
      }
      else
      {
        app.phase = "error";
        app.resultCode = result.code;
        app.resultArg = result.arg;
        app.statusText = DescribeFailure(result.code, result.arg, app.ru);
      }
      app.Redraw();
      continue;
    }
    if (!XPending(app.dpy))
    {
      struct timespec ts = {0, 20 * 1000 * 1000};
      nanosleep(&ts, nullptr);
    }
  }
  app.Close();
  if (app.phase == "done")
    return 0;
  if (app.phase == "cancelled")
    return 2;
  return app.phase == "error" ? 1 : 0;
}