// Portable checks for the entry-name policy of the graphical self-extractor.
#include "../src/sfxgui/sfx_paths.h"

#include <cstdio>
#include <string>

namespace
{
int failures = 0;
int checks = 0;

void Accept(const char *name, bool windows)
{
  ++checks;
  const sez7sfx::NameVerdict verdict = sez7sfx::CheckEntryName(name, windows);
  if (!verdict.ok)
  {
    std::printf("FAIL accepted expected, got %s: %s\n", verdict.reason, name);
    ++failures;
  }
}

void Refuse(const char *name, bool windows, const char *reason)
{
  ++checks;
  const sez7sfx::NameVerdict verdict = sez7sfx::CheckEntryName(name, windows);
  if (verdict.ok)
  {
    std::printf("FAIL refused expected (%s): %s\n", reason, name);
    ++failures;
    return;
  }
  if (std::string(verdict.reason) != reason)
  {
    std::printf("FAIL reason for %s: %s instead of %s\n", name, verdict.reason, reason);
    ++failures;
  }
}
} // namespace

int main()
{
  Accept("a.txt", false);
  Accept("folder/sub/file.bin", false);
  Accept("folder/", false);
  Accept("spaces and -dashes.txt", false);
  Accept("Cyrillic/имя файла.txt", false);
  Accept("a.b.c", false);
  Accept("windows\\path\\file.txt", true); // backslash is a separator there

  Refuse("", false, "empty");
  Refuse("/etc/passwd", false, "absolute");
  Refuse("..", false, "parent");
  Refuse("a/../b", false, "parent");
  Refuse("./a", false, "dot");
  Refuse("a//b", false, "separator");
  Refuse("a\\b", false, "backslash");
  Refuse("bad\nname", false, "control");
  Refuse(std::string("x\x7f" "y").c_str(), false, "control");

  Refuse("C:\\windows", true, "absolute");
  Refuse("c:file.txt", true, "absolute");
  Refuse("folder/file:stream", true, "invalid");
  Refuse("con", true, "device");
  Refuse("NUL.txt", true, "device");
  Refuse("com7", true, "device");
  Refuse("folder/trailing.", true, "trailing");
  Refuse("folder/trailing ", true, "trailing");
  Refuse("bad<name", true, "invalid");
  Refuse("bad?name", true, "invalid");
  Refuse("bad|name", true, "invalid");

  const std::string longPart(201, 'a');
  Refuse(longPart.c_str(), false, "long");
  std::string manyParts;
  for (int i = 0; i < 30; i++)
    manyParts += std::string(150, 'c') + "/";
  Refuse(manyParts.c_str(), false, "long");

  ++checks;
  if (!sez7sfx::CheckDestination("/tmp/out").ok)
  {
    std::printf("FAIL absolute destination refused\n");
    ++failures;
  }
  ++checks;
  if (sez7sfx::CheckDestination("relative/out").ok)
  {
    std::printf("FAIL relative destination accepted\n");
    ++failures;
  }
  ++checks;
  if (sez7sfx::CheckDestination("").ok)
  {
    std::printf("FAIL empty destination accepted\n");
    ++failures;
  }
  ++checks;
  if (sez7sfx::CheckDestination("/tmp/bad\nname").ok)
  {
    std::printf("FAIL control character in destination accepted\n");
    ++failures;
  }

  if (failures)
  {
    std::printf("SFX_PATHS_FAILED %d of %d\n", failures, checks);
    return 1;
  }
  std::printf("SFX_PATHS_OK %d checks\n", checks);
  return 0;
}