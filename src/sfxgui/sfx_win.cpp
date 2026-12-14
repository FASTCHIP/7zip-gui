// Graphical self-extractor front-end for Windows (Win32 GDI, no toolkit).
//
// The archive is the program itself: the 7z payload follows the executable.
// Extraction only, no automatic launch of unpacked files. A headless mode
// (--extract-to DIR) shares the same engine so it can be tested without a
// visible window; test-only hooks are compiled in with SEZ7_SFX_TEST.

#include "sfx_engine.h"
#include "sfx_paths.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <shlobj.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// 7-Zip's Windows/DLL.cpp expects this handle to exist in the program image.
HINSTANCE g_hInstance = NULL;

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
  const wchar_t *title;
  const wchar_t *archive;
  const wchar_t *dest;
  const wchar_t *browse;
  const wchar_t *password;
  const wchar_t *hint;
  const wchar_t *extract;
  const wchar_t *cancel;
  const wchar_t *close;
  const wchar_t *ready;
  const wchar_t *extracting;
  const wchar_t *preparing;
  const wchar_t *done;
  const wchar_t *cancelled;
};

const Labels g_en = {
    L"7zip-gui - extract files", L"Archive:", L"Extract to:", L"Browse...",
    L"Password:", L"(if required)", L"Extract", L"Cancel", L"Close",
    L"Ready to extract", L"Extracting", L"Reading archive", L"Done", L"Cancelled"};

const Labels g_ru = {
    L"7zip-gui — распаковка", L"Архив:", L"Распаковать в:", L"Обзор...",
    L"Пароль:", L"(если нужен)", L"Распаковать", L"Отмена", L"Закрыть",
    L"Готово к распаковке", L"Распаковка", L"Чтение архива", L"Готово", L"Отменено"};

std::wstring FromUtf8(const std::string &text)
{
  if (text.empty())
    return std::wstring();
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), NULL, 0);
  std::wstring wide((size_t)size, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), &wide[0], size);
  return wide;
}

std::string ToUtf8(const std::wstring &text)
{
  if (text.empty())
    return std::string();
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), NULL, 0, NULL, NULL);
  std::string utf8((size_t)size, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &utf8[0], size, NULL, NULL);
  return utf8;
}

std::wstring GetEnvW(const wchar_t *name)
{
  wchar_t buffer[4096];
  const DWORD n = GetEnvironmentVariableW(name, buffer, (DWORD)(sizeof(buffer) / sizeof(buffer[0])));
  if (n == 0 || n >= sizeof(buffer) / sizeof(buffer[0]))
    return std::wstring();
  return std::wstring(buffer, n);
}

std::wstring OwnPath()
{
  std::vector<wchar_t> buffer(4096);
  for (;;)
  {
    const DWORD n = GetModuleFileNameW(NULL, buffer.data(), (DWORD)buffer.size());
    if (n == 0)
      return std::wstring();
    if (n < buffer.size())
      return std::wstring(buffer.data(), n);
    buffer.resize(buffer.size() * 2);
  }
}

std::wstring BaseName(const std::wstring &path)
{
  const size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring HomeDir()
{
  const std::wstring profile = GetEnvW(L"USERPROFILE");
  if (!profile.empty())
    return profile;
  return L"C:\\";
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

struct App;

App *g_app = NULL;

LRESULT CALLBACK SfxWindowProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam);

struct App : sez7sfx::Ui
{
  HWND win = NULL;
  HDC mem = NULL;
  HBITMAP bitmap = NULL;
  HFONT font = NULL;
  HFONT fontBold = NULL;
  bool ru = false;
  const Labels *L = &g_en;

  std::wstring archivePath;
  std::wstring archiveName;
  std::wstring dest;
  std::wstring password;
  std::string phase = "ready";
  std::string statusText;
  bool running = false;
  bool cancelled = false;
  bool shouldClose = false;
  bool pendingStart = false;
  int focus = 0; // 0 none, 1 destination, 2 password
  unsigned long long done = 0;
  unsigned long long total = 0;

#ifdef SEZ7_SFX_TEST
  bool offscreen = false; // draw into the memory bitmap only, no window
  ULONGLONG startTick = 0;
  std::wstring shotPath;
  std::wstring shot2Path;
  std::wstring clickAction;
  unsigned shotMs = 500;
  unsigned shot2Ms = 1500;
  unsigned clickMs = 300;
  unsigned cancelMs = 0;
  unsigned exitMs = 0;
  bool shotExit = false;
  bool shotTaken = false;
  bool shot2Taken = false;
  bool clickDone = false;
#endif

  // ---- sez7sfx::Ui
  void SetStatus(const char *code, const std::string &arg) override;
  void Progress(unsigned long long doneBytes, unsigned long long totalBytes) override;
  void Pump() override;
  bool Cancelled() override { return cancelled; }
  bool AskPassword(std::string &out) override;

  bool Open();
  void Close();
  void Layout(Rect &destField, Rect &browseBtn, Rect &pwField, Rect &bar,
              Rect &bExtract, Rect &bCancel, Rect &bClose) const;
  void Redraw();
  void Paint();
  void Text(int x, int y, const std::wstring &s, COLORREF color, bool bold = false);
  void Fill(const Rect &r, COLORREF color);
  void Framed(const Rect &r, COLORREF fill, COLORREF border);
  void Button(const Rect &r, const std::wstring &label, bool enabled);
  void Field(const Rect &r, const std::wstring &value, bool masked, bool focused);
  void OnClick(int x, int y);
  void OnKey(unsigned code, wchar_t ch);
  void Browse();
  void HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
  void Tick();
  void StartExtract();
#ifdef SEZ7_SFX_TEST
  bool SaveShot(const std::wstring &path);
#endif
  std::wstring W(const std::string &utf8) const { return FromUtf8(utf8); }
};

void App::Fill(const Rect &r, COLORREF color)
{
  RECT rc = {r.x, r.y, r.x + r.w, r.y + r.h};
  HBRUSH brush = CreateSolidBrush(color);
  FillRect(mem, &rc, brush);
  DeleteObject(brush);
}

void App::Framed(const Rect &r, COLORREF fill, COLORREF border)
{
  Fill(r, fill);
  RECT rc = {r.x, r.y, r.x + r.w, r.y + r.h};
  HBRUSH brush = CreateSolidBrush(border);
  FrameRect(mem, &rc, brush);
  DeleteObject(brush);
}

void App::Text(int x, int y, const std::wstring &s, COLORREF color, bool bold)
{
  if (s.empty())
    return;
  const HGDIOBJ old = SelectObject(mem, bold ? fontBold : font);
  SetBkMode(mem, TRANSPARENT);
  SetTextColor(mem, color);
  TextOutW(mem, x, y, s.c_str(), (int)s.size());
  SelectObject(mem, old);
}

void App::Button(const Rect &r, const std::wstring &label, bool enabled)
{
  Framed(r, enabled ? RGB(255, 255, 255) : RGB(242, 243, 245), RGB(184, 188, 196));
  RECT rc = {r.x, r.y, r.x + r.w, r.y + r.h};
  const HGDIOBJ old = SelectObject(mem, font);
  SetBkMode(mem, TRANSPARENT);
  SetTextColor(mem, enabled ? RGB(27, 29, 33) : RGB(107, 114, 128));
  DrawTextW(mem, label.c_str(), (int)label.size(), &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  SelectObject(mem, old);
}

void App::Field(const Rect &r, const std::wstring &value, bool masked, bool focused)
{
  Framed(r, RGB(255, 255, 255), focused ? RGB(47, 111, 208) : RGB(184, 188, 196));
  std::wstring shown = masked ? std::wstring(value.size(), L'*') : value;
  const size_t budget = (size_t)((r.w - 12) / 7);
  if (shown.size() > budget && budget > 4)
    shown = L"..." + shown.substr(shown.size() - (budget - 3));
  RECT rc = {r.x + 6, r.y, r.x + r.w - 6, r.y + r.h};
  const HGDIOBJ old = SelectObject(mem, font);
  SetBkMode(mem, TRANSPARENT);
  SetTextColor(mem, RGB(27, 29, 33));
  DrawTextW(mem, shown.c_str(), (int)shown.size(), &rc,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(mem, old);
}

void App::Layout(Rect &destField, Rect &browseBtn, Rect &pwField, Rect &bar,
                 Rect &bExtract, Rect &bCancel, Rect &bClose) const
{
  destField = {130, 96, 470, 26};
  browseBtn = {612, 96, 128, 26};
  pwField = {130, 132, 260, 26};
  bar = {20, 176, 720, 20};
  bExtract = {20, kHeight - 44, 150, 30};
  bCancel = {182, kHeight - 44, 130, 30};
  bClose = {kWidth - 150, kHeight - 44, 130, 30};
}

void App::Paint()
{
#ifdef SEZ7_SFX_TEST
  fprintf(stderr, "sfx: paint phase=%s running=%d\n", phase.c_str(), running ? 1 : 0);
#endif
  Fill({0, 0, kWidth, kHeight}, RGB(242, 243, 245));
  Text(20, 16, L->title, RGB(27, 29, 33), true);
  {
    RECT line = {20, 42, kWidth - 20, 43};
    HBRUSH brush = CreateSolidBrush(RGB(184, 188, 196));
    FillRect(mem, &line, brush);
    DeleteObject(brush);
  }

  Text(20, 64, std::wstring(L->archive) + L" " + archiveName, RGB(27, 29, 33));

  Rect destField, browseBtn, pwField, bar, bExtract, bCancel, bClose;
  Layout(destField, browseBtn, pwField, bar, bExtract, bCancel, bClose);

  Text(20, 100, L->dest, RGB(27, 29, 33));
  Field(destField, dest, false, focus == 1);
  Button(browseBtn, L->browse, !running);

  Text(20, 136, L->password, RGB(27, 29, 33));
  Field(pwField, password, true, focus == 2);
  Text(pwField.x + pwField.w + 12, 136, L->hint, RGB(107, 114, 128));

  Framed(bar, RGB(255, 255, 255), RGB(184, 188, 196));
  if (total > 0 || phase == "done")
  {
    double ratio = 1.0;
    if (total > 0)
      ratio = (double)done / (double)total;
    if (ratio > 1.0)
      ratio = 1.0;
    const int width = (int)((bar.w - 2) * ratio);
    if (width > 0)
      Fill({bar.x + 1, bar.y + 1, width, bar.h - 2}, RGB(47, 111, 208));
  }
  wchar_t percent[32];
  if (total > 0)
    swprintf(percent, 32, L"%d%%", (int)(done >= total ? 100 : (done * 100) / total));
  else
    wcscpy(percent, phase == "done" ? L"100%" : L"0%");
  {
    const HGDIOBJ old = SelectObject(mem, font);
    SIZE size = {0, 0};
    GetTextExtentPoint32W(mem, percent, (int)wcslen(percent), &size);
    SetTextColor(mem, RGB(27, 29, 33));
    SetBkMode(mem, TRANSPARENT);
    TextOutW(mem, bar.x + bar.w - size.cx - 8, bar.y + (bar.h - size.cy) / 2, percent,
             (int)wcslen(percent));
    SelectObject(mem, old);
  }

  std::wstring status;
  if (phase == "extracting")
    status = std::wstring(L->extracting) + L" " + W(statusText);
  else if (phase == "preparing")
    status = L->preparing;
  else if (phase == "done")
    status = L->done;
  else if (phase == "cancelled")
    status = L->cancelled;
  else if (phase == "error")
    status = statusText.empty() ? (ru ? L"Отказ" : L"Refused") : W(statusText);
  else
    status = L->ready;
  Text(20, 212, status, RGB(27, 29, 33));

  Button(bExtract, L->extract, !running && !dest.empty());
  Button(bCancel, L->cancel, running);
  Button(bClose, L->close, true);
}

void App::Redraw()
{
  if (!mem)
    return;
  Paint();
  if (!win)
    return; // offscreen test mode: the memory bitmap is the surface
  HDC dc = GetDC(win);
  if (dc)
  {
    BitBlt(dc, 0, 0, kWidth, kHeight, mem, 0, 0, SRCCOPY);
    ReleaseDC(win, dc);
  }
}

bool App::Open()
{
  HDC screen = GetDC(NULL);
  mem = CreateCompatibleDC(screen);
  bitmap = CreateCompatibleBitmap(screen, kWidth, kHeight);
  if (screen)
    ReleaseDC(NULL, screen);
  if (!mem || !bitmap)
    return false;
  SelectObject(mem, bitmap);

  font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                     DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
  fontBold = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

  const std::wstring forced = GetEnvW(L"SEZ7_SFX_LANG");
  bool wantsRu = _wcsnicmp(forced.c_str(), L"ru", 2) == 0;
  if (forced.empty())
    wantsRu = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
  ru = wantsRu;
  L = ru ? &g_ru : &g_en;

#ifdef SEZ7_SFX_TEST
  // Offscreen mode: paint into the memory bitmap and drive the same handlers
  // without any window, so the layout can be verified where no private
  // interactive desktop is available.
  offscreen = GetEnvW(L"SEZ7_SFX_OFFSCREEN") == L"1";
  if (offscreen)
  {
    g_app = this;
    Redraw();
    return true;
  }
#endif

  WNDCLASSEXW wc;
  ZeroMemory(&wc, sizeof(wc));
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = SfxWindowProc;
  wc.hInstance = GetModuleHandleW(NULL);
  wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  wc.hbrBackground = NULL;
  wc.lpszClassName = L"7zipguiSfxWindow";
  static bool registered = false;
  if (!registered)
  {
    if (!RegisterClassExW(&wc))
      return false;
    registered = true;
  }

  RECT rc = {0, 0, kWidth, kHeight};
  AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
  win = CreateWindowExW(0, wc.lpszClassName, L->title,
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
                        NULL, NULL, wc.hInstance, NULL);
  if (!win)
    return false;
  SetWindowLongPtrW(win, GWLP_WNDPROC, (LONG_PTR)SfxWindowProc);
  g_app = this;
  ShowWindow(win, SW_SHOW);
  UpdateWindow(win);
  SetTimer(win, 1, 15, NULL);
  Redraw();
  return true;
}

void App::Close()
{
  if (win)
  {
    KillTimer(win, 1);
    DestroyWindow(win);
    win = NULL;
  }
  if (font)
  {
    DeleteObject(font);
    font = NULL;
  }
  if (fontBold)
  {
    DeleteObject(fontBold);
    fontBold = NULL;
  }
  if (mem)
  {
    DeleteDC(mem);
    mem = NULL;
  }
  if (bitmap)
  {
    DeleteObject(bitmap);
    bitmap = NULL;
  }
  g_app = NULL;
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
#ifdef SEZ7_SFX_TEST
  if (startTick == 0)
    startTick = GetTickCount64();
  // Scripted cancel must act during extraction, when the engine calls Pump()
  // and the main loop does not run.
  if (cancelMs && running && !cancelled && GetTickCount64() - startTick >= cancelMs)
    cancelled = true;
#endif
  MSG msg;
  while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
  {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

bool App::AskPassword(std::string &out)
{
  out = ToUtf8(password);
  return !out.empty();
}

void App::Browse()
{
  BROWSEINFOW info;
  ZeroMemory(&info, sizeof(info));
  info.hwndOwner = win;
  info.lpszTitle = ru ? L"Каталог для распаковки" : L"Folder to extract into";
  info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  LPITEMIDLIST id = SHBrowseForFolderW(&info);
  if (!id)
    return;
  wchar_t path[MAX_PATH];
  if (SHGetPathFromIDListW(id, path))
    dest = path;
  CoTaskMemFree(id);
  focus = 1;
  Redraw();
}

void App::OnClick(int x, int y)
{
  Rect destField, browseBtn, pwField, bar, bExtract, bCancel, bClose;
  Layout(destField, browseBtn, pwField, bar, bExtract, bCancel, bClose);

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
    Browse();
}

void App::OnKey(unsigned code, wchar_t ch)
{
  if (code == VK_ESCAPE)
  {
    shouldClose = true;
    return;
  }
  if (focus == 0)
    return;
  std::wstring &target = (focus == 1) ? dest : password;
  if (code == VK_BACK)
  {
    if (!target.empty())
      target.erase(target.size() - 1);
  }
  else if (code == VK_RETURN)
  {
    if (focus == 2 && !dest.empty() && !running)
      pendingStart = true;
  }
  else if (code == 0 && ch >= 0x20)
  {
    target.push_back(ch);
  }
  Redraw();
}

void App::Tick()
{
#ifdef SEZ7_SFX_TEST
  if (!clickDone && !clickAction.empty())
  {
    static ULONGLONG clickStart = 0;
    if (clickStart == 0)
      clickStart = GetTickCount64();
    if (GetTickCount64() - clickStart >= clickMs)
    {
      clickDone = true;
      if (clickAction == L"extract")
        pendingStart = true;
      else if (clickAction == L"cancel")
        cancelled = true;
      else if (clickAction == L"close")
        shouldClose = true;
      else if (clickAction == L"browse")
        Browse();
    }
  }
  {
    if (startTick == 0)
      startTick = GetTickCount64();
    const ULONGLONG elapsed = GetTickCount64() - startTick;
    if (!shotTaken && !shotPath.empty() && elapsed >= shotMs)
    {
      shotTaken = true;
      SaveShot(shotPath);
    }
    if (!shot2Taken && !shot2Path.empty() && elapsed >= shot2Ms)
    {
      shot2Taken = true;
      SaveShot(shot2Path);
    }
    if (cancelMs && running && !cancelled && elapsed >= cancelMs)
      cancelled = true;
    if (exitMs && elapsed >= exitMs)
      shouldClose = true;
  }
#endif
}

#ifdef SEZ7_SFX_TEST
bool App::SaveShot(const std::wstring &path)
{
  fprintf(stderr, "sfx: shot %ls phase=%s running=%d done=%llu/%llu\n",
          path.c_str(), phase.c_str(), running ? 1 : 0, done, total);
  if (!mem || !bitmap)
    return false;
  BITMAPINFO info;
  ZeroMemory(&info, sizeof(info));
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = kWidth;
  info.bmiHeader.biHeight = kHeight; // bottom-up
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 24;
  info.bmiHeader.biCompression = BI_RGB;
  const int stride = ((kWidth * 3 + 3) / 4) * 4;
  std::vector<unsigned char> pixels((size_t)stride * kHeight);
  if (!GetDIBits(mem, bitmap, 0, (UINT)kHeight, pixels.data(), &info, DIB_RGB_COLORS))
    return false;
  BITMAPFILEHEADER header;
  ZeroMemory(&header, sizeof(header));
  header.bfType = 0x4D42;
  header.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
  header.bfSize = header.bfOffBits + (DWORD)pixels.size();
  FILE *file = _wfopen(path.c_str(), L"wb");
  if (!file)
    return false;
  bool ok = fwrite(&header, sizeof(header), 1, file) == 1;
  ok = ok && fwrite(&info.bmiHeader, sizeof(info.bmiHeader), 1, file) == 1;
  ok = ok && fwrite(pixels.data(), pixels.size(), 1, file) == 1;
  fclose(file);
  return ok;
}
#endif

void App::StartExtract()
{
  pendingStart = false;
  running = true;
  cancelled = false;
  done = 0;
  total = 0;
  phase = "preparing";
  Redraw();
  const sez7sfx::Result result = sez7sfx::Extract(ToUtf8(archivePath), ToUtf8(dest), this);
  running = false;
  if (result.kind == sez7sfx::Result::Ok)
    phase = "done";
  else if (result.kind == sez7sfx::Result::Cancelled)
    phase = "cancelled";
  else
  {
    phase = "error";
    statusText = DescribeFailure(result.code, result.arg, ru);
  }
  Redraw();
}

// Window procedure: forwards everything to the single App instance.
LRESULT CALLBACK SfxWindowProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam)
{
  App *app = g_app;
  if (!app)
    return DefWindowProcW(window, msg, wParam, lParam);
  switch (msg)
  {
  case WM_PAINT:
  {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(window, &ps);
    if (app->mem)
      BitBlt(dc, 0, 0, kWidth, kHeight, app->mem, 0, 0, SRCCOPY);
    EndPaint(window, &ps);
    return 0;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_LBUTTONDOWN:
    SetFocus(window);
    app->OnClick((int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam));
    return 0;
  case WM_CHAR:
    app->OnKey(0, (wchar_t)wParam);
    return 0;
  case WM_KEYDOWN:
    app->OnKey((unsigned)wParam, 0);
    return 0;
  case WM_CLOSE:
    app->shouldClose = true;
    return 0;
  case WM_TIMER:
    app->Tick();
    return 0;
  default:
    break;
  }
  return DefWindowProcW(window, msg, wParam, lParam);
}

struct ConsoleUi : sez7sfx::Ui
{
  unsigned long long last = 0;
  void SetStatus(const char *code, const std::string &arg) override
  {
    fprintf(stderr, "sfx: %s %s\n", code, arg.c_str());
  }
  void Progress(unsigned long long doneBytes, unsigned long long totalBytes) override
  {
    if (totalBytes == 0 || doneBytes == totalBytes)
      return;
    const unsigned long long step = totalBytes / 10;
    if (step == 0 || doneBytes / step != last)
    {
      last = doneBytes / step;
      fprintf(stderr, "sfx: %llu/%llu\n", doneBytes, totalBytes);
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

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int)
{
  g_hInstance = instance;
  int argc = 0;
  LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  const std::wstring ownPath = OwnPath();
  std::wstring dest;
  bool headless = false;
  bool stdinPassword = false;
  for (int i = 1; argv && i < argc; i++)
  {
    const std::wstring arg = argv[i];
    if (arg == L"--extract-to" && i + 1 < argc)
    {
      dest = argv[++i];
      headless = true;
    }
    else if (arg == L"--password-stdin")
      stdinPassword = true;
    else if (arg == L"--version" || arg == L"-v")
    {
      printf("7zip-gui SFX\n");
      fflush(stdout);
      return 0;
    }
    else if (arg == L"--help" || arg == L"-h")
    {
      printf("Usage: 7zGui.exe [--extract-to DIR [--password-stdin]]\n"
             "Without arguments a window opens; extraction only, no autorun.\n");
      fflush(stdout);
      return 0;
    }
    else
    {
      fprintf(stderr, "sfx: unknown argument\n");
      fflush(stderr);
      return 3;
    }
  }
  if (argv)
    LocalFree(argv);

  App app;
  app.archivePath = ownPath;
  app.archiveName = BaseName(ownPath);
  std::wstring base = app.archiveName;
  const size_t dot = base.rfind(L'.');
  if (dot != std::wstring::npos && dot > 0)
    base = base.substr(0, dot);
  app.dest = HomeDir() + L"\\" + base;
  if (!dest.empty())
    app.dest = dest;

  if (headless)
  {
    ConsoleUi console;
    if (stdinPassword)
    {
      std::string line;
      int c;
      while ((c = fgetc(stdin)) != EOF && c != '\n')
        line.push_back((char)c);
      ConsoleUi::gPassword = line;
    }
    const sez7sfx::Result result = sez7sfx::Extract(ToUtf8(app.archivePath), ToUtf8(app.dest), &console);
    if (result.kind == sez7sfx::Result::Ok)
    {
      printf("SFX_EXTRACT_OK files=%u bytes=%llu\n", result.files, result.bytes);
      fflush(stdout);
      return 0;
    }
    if (result.kind == sez7sfx::Result::Cancelled)
    {
      printf("SFX_EXTRACT_CANCELLED\n");
      fflush(stdout);
      return 2;
    }
    printf("SFX_EXTRACT_FAILED %s %s\n", result.code.c_str(), result.arg.c_str());
    fflush(stdout);
    return 1;
  }

#ifdef SEZ7_SFX_TEST
  app.shotPath = GetEnvW(L"SEZ7_SFX_SHOT");
  app.shot2Path = GetEnvW(L"SEZ7_SFX_SHOT2");
  app.clickAction = GetEnvW(L"SEZ7_SFX_CLICK");
  app.shotExit = GetEnvW(L"SEZ7_SFX_SHOT_EXIT") == L"1";
  {
    const std::wstring ms = GetEnvW(L"SEZ7_SFX_SHOT_MS");
    if (!ms.empty())
      app.shotMs = (unsigned)_wtoi(ms.c_str());
    const std::wstring ms2 = GetEnvW(L"SEZ7_SFX_SHOT2_MS");
    if (!ms2.empty())
      app.shot2Ms = (unsigned)_wtoi(ms2.c_str());
    const std::wstring click = GetEnvW(L"SEZ7_SFX_CLICK_MS");
    if (!click.empty())
      app.clickMs = (unsigned)_wtoi(click.c_str());
    const std::wstring cancel = GetEnvW(L"SEZ7_SFX_CANCEL_MS");
    if (!cancel.empty())
      app.cancelMs = (unsigned)_wtoi(cancel.c_str());
    const std::wstring exitMs = GetEnvW(L"SEZ7_SFX_EXIT_MS");
    if (!exitMs.empty())
      app.exitMs = (unsigned)_wtoi(exitMs.c_str());
  }
#endif

  if (!app.Open())
  {
    fprintf(stderr, "sfx: cannot create the window\n");
    return 3;
  }
  for (;;)
  {
    app.Pump();
#ifdef SEZ7_SFX_TEST
    app.Tick(); // no WM_TIMER without a window in offscreen mode
#endif
    if (app.shouldClose)
      break;
    if (app.pendingStart)
    {
      app.StartExtract();
      continue;
    }
    if (!PeekMessageW(NULL, NULL, 0, 0, PM_NOREMOVE))
      Sleep(15);
  }
  app.Close();
  if (app.phase == "done")
    return 0;
  if (app.phase == "cancelled")
    return 2;
  return app.phase == "error" ? 1 : 0;
}