// Test-only launcher for the Windows graphical SFX.
//
// The self-extractor is started on a private window station desktop, so no
// window ever appears on the interactive desktop of the machine running the
// tests. The SFX build with SEZ7_SFX_TEST writes its own screenshots; this
// helper only creates the isolated desktop and reports the child's exit code.
//
//   g++ -O1 -o sfxprobe.exe tests/win-desktop-probe.cpp -luser32
//   sfxprobe.exe <sfx.exe> [timeout-seconds]

#include <windows.h>
#include <cwchar>
#include <cstdio>
#include <cstdlib>

// Name of the window station this process is attached to. A private station
// (not WinSta0) is already isolated from the interactive desktop, so the child
// can run on the station's default desktop.
static void WindowStationName(wchar_t *out, size_t count)
{
  wchar_t name[256];
  DWORD length = 0;
  out[0] = 0;
  if (GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, name,
                                (DWORD)sizeof(name), &length))
    wcsncpy(out, name, count - 1);
  out[count - 1] = 0;
}

int main(int argc, char **argv)
{
  if (argc < 2)
  {
    std::fprintf(stderr, "usage: sfxprobe <sfx.exe> [timeout-seconds]\n");
    return 3;
  }
  const int timeoutSeconds = argc > 2 ? std::atoi(argv[2]) : 20;

  wchar_t exe[MAX_PATH];
  wchar_t wideArg[MAX_PATH];
  MultiByteToWideChar(CP_ACP, 0, argv[1], -1, wideArg, MAX_PATH);
  if (!GetFullPathNameW(wideArg, MAX_PATH, exe, NULL))
  {
    std::fprintf(stderr, "probe: cannot resolve the executable\n");
    return 3;
  }

  const wchar_t *desktopName = L"hermes-sfx-probe";
  wchar_t station[256];
  WindowStationName(station, 256);
  HDESK desktop = NULL;
  wchar_t desktopPath[MAX_PATH] = {0};
  if (wcscmp(station, L"WinSta0") == 0)
  {
    desktop = CreateDesktopW(desktopName, NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!desktop)
    {
      std::fprintf(stderr, "probe: cannot create the private desktop (err %lu)\n",
                   (unsigned long)GetLastError());
      return 3;
    }
    swprintf(desktopPath, MAX_PATH, L"%s\\%s", station, desktopName);
  }
  else
  {
    // Private window station: its default desktop is invisible to the user.
    std::printf("PROBE_STATION %ls\n", station);
    std::fflush(stdout);
  }

  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  ZeroMemory(&si, sizeof(si));
  ZeroMemory(&pi, sizeof(pi));
  si.cb = sizeof(si);
  si.lpDesktop = desktopPath[0] ? desktopPath : NULL;

  wchar_t commandLine[MAX_PATH * 2];
  swprintf(commandLine, MAX_PATH * 2, L"\"%s\"", exe);

  if (!CreateProcessW(exe, commandLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
  {
    std::fprintf(stderr, "probe: cannot start the SFX (err %lu)\n",
                 (unsigned long)GetLastError());
    CloseDesktop(desktop);
    return 3;
  }
  const DWORD wait = WaitForSingleObject(pi.hProcess, (DWORD)timeoutSeconds * 1000);
  DWORD code = 0;
  if (wait == WAIT_TIMEOUT)
  {
    TerminateProcess(pi.hProcess, 99);
    WaitForSingleObject(pi.hProcess, 5000);
    std::printf("PROBE_TIMEOUT\n");
  }
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  CloseDesktop(desktop);
  std::printf("PROBE_EXIT %lu\n", (unsigned long)code);
  return 0;
}