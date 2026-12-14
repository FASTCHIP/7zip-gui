// Portable checks for the 8-bit text encoding of the graphical self-extractor.
#include "../src/sfxgui/sfx_charset.h"

#include <cstdio>
#include <string>

namespace
{
int failures = 0;
int checks = 0;

std::string Hex(const std::string &value)
{
  static const char digits[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < value.size(); ++i)
  {
    if (i)
      out.push_back(' ');
    const unsigned char byte = (unsigned char)value[i];
    out.push_back(digits[byte >> 4]);
    out.push_back(digits[byte & 0x0F]);
  }
  return out;
}

void Expect(const char *label, const std::string &utf8, int charset, const std::string &expected)
{
  ++checks;
  const std::string actual = sez7sfx::Encode(utf8, charset);
  if (actual == expected)
    return;
  ++failures;
  std::printf("FAIL %s: got [%s] want [%s]\n", label, Hex(actual).c_str(), Hex(expected).c_str());
}

// Reference bytes come from the ISO8859-5 and KOI8-R tables, not from this code.
void TestTables()
{
  Expect("cyrillic-names iso8859-5", "Архив:", sez7sfx::CharsetIso88595,
         std::string("\xb0\xe0\xe5\xd8\xd2:", 6));
  Expect("cancel iso8859-5", "Отмена", sez7sfx::CharsetIso88595,
         std::string("\xbe\xe2\xdc\xd5\xdd\xd0", 6));
  Expect("done iso8859-5", "Готово", sez7sfx::CharsetIso88595,
         std::string("\xb3\xde\xe2\xde\xd2\xde", 6));
  Expect("soft sign iso8859-5", "Ёжик", sez7sfx::CharsetIso88595, std::string("\xa1\xd6\xd8\xda", 4));
  Expect("parens iso8859-5", "(если нужен)", sez7sfx::CharsetIso88595,
         std::string("(\xd5\xe1\xdb\xd8 \xdd\xe3\xd6\xd5\xdd)", 12));
  Expect("cancel koi8-r", "Отмена", sez7sfx::CharsetKoi8R, std::string("\xef\xd4\xcd\xc5\xce\xc1", 6));
  Expect("soft sign koi8-r", "Ёжик", sez7sfx::CharsetKoi8R, std::string("\xb3\xd6\xc9\xcb", 4));
  Expect("mixed iso8859-5", "Архив: 42", sez7sfx::CharsetIso88595,
         std::string("\xb0\xe0\xe5\xd8\xd2: 42", 9));
}

void TestAsciiAndLatin()
{
  Expect("ascii latin", "Extract 100%", sez7sfx::CharsetLatin, "Extract 100%");
  Expect("latin1 latin", "caf\xc3\xa9", sez7sfx::CharsetLatin, std::string("caf\xe9", 4));
  Expect("cyrillic latin", "Архив", sez7sfx::CharsetLatin, "?????");
  Expect("ascii is unchanged", "f0001.bin", sez7sfx::CharsetIso88595, "f0001.bin");
  Expect("unicode passthrough", "Распаковать", sez7sfx::CharsetUnicode, "Распаковать");
  Expect("unicode ascii", "Extract", sez7sfx::CharsetUnicode, "Extract");
}

void TestFallbacks()
{
  // г = U+0433 sits at 0xB0 + 0x23 in ISO8859-5, so the reference byte is 0xD3.
  Expect("ellipsis to dots", "готово\xe2\x80\xa6", sez7sfx::CharsetIso88595,
         std::string("\xd3\xde\xe2\xde\xd2\xde.", 7));
  Expect("non-breaking space", "a\xc2\xa0" "b", sez7sfx::CharsetIso88595, "a b");
  Expect("quotes to ascii", "\xc2\xab" "x" "\xc2\xbb", sez7sfx::CharsetIso88595, "\"x\"");
  Expect("unknown to question", "\xf0\x9f\x98\x80", sez7sfx::CharsetIso88595, "?");
}

void TestBrokenInput()
{
  // Truncated and invalid sequences must not crash or read past the buffer.
  Expect("truncated tail", "a\xd0", sez7sfx::CharsetIso88595, "a?");
  Expect("stray continuation", "a\x80" "b", sez7sfx::CharsetIso88595, "a?b");
  Expect("bad continuation", "\xd0\x20", sez7sfx::CharsetIso88595, "? ");
  Expect("empty string", "", sez7sfx::CharsetIso88595, "");
  ++checks;
  size_t index = 0;
  const std::string lone("\xc3", 1);
  const unsigned cp = sez7sfx::NextCodePoint(lone, index);
  if (cp != 0xFFFD || index != 1)
  {
    std::printf("FAIL lone lead byte: cp=%u index=%zu\n", cp, index);
    ++failures;
  }
  ++checks;
  if (sez7sfx::CharsetHasCyrillic(sez7sfx::CharsetLatin) ||
      !sez7sfx::CharsetHasCyrillic(sez7sfx::CharsetIso88595) ||
      !sez7sfx::CharsetHasCyrillic(sez7sfx::CharsetKoi8R) ||
      !sez7sfx::CharsetHasCyrillic(sez7sfx::CharsetUnicode))
  {
    std::printf("FAIL cyrillic capability flags\n");
    ++failures;
  }
}
} // namespace

int main()
{
  TestTables();
  TestAsciiAndLatin();
  TestFallbacks();
  TestBrokenInput();
  if (failures)
  {
    std::printf("SFX_CHARSET_FAILED %d of %d\n", failures, checks);
    return 1;
  }
  std::printf("SFX_CHARSET_OK %d checks\n", checks);
  return 0;
}