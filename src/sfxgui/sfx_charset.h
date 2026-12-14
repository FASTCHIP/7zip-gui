// 8-bit text encoding for the plain-Xlib front-end.
// Strings inside the program are UTF-8, but X core fonts are 8-bit. Russian
// labels are drawn only when the server offers a Unicode (iso10646-1) core font
// or an 8-bit Cyrillic one (ISO8859-5, KOI8-R); everything else stays ASCII.
#ifndef SEZ7_SFX_CHARSET_H
#define SEZ7_SFX_CHARSET_H

#include <string>

namespace sez7sfx
{
enum Charset
{
  CharsetLatin = 0, // ISO8859-1 core font: ASCII and Latin-1 only
  CharsetIso88595 = 1,
  CharsetKoi8R = 2,
  CharsetUnicode = 3 // iso10646-1 core font: the UTF-8 byte stream is passed through
};

inline bool CharsetHasCyrillic(int charset)
{
  return charset == CharsetIso88595 || charset == CharsetKoi8R || charset == CharsetUnicode;
}

// Decodes one UTF-8 sequence and advances index. Invalid input yields U+FFFD and
// consumes a single byte, so a broken string never loops or overruns.
inline unsigned NextCodePoint(const std::string &text, size_t &index)
{
  const unsigned char lead = (unsigned char)text[index];
  unsigned extra = 0;
  unsigned cp = 0;
  if (lead < 0x80)
  {
    ++index;
    return lead;
  }
  if ((lead & 0xE0) == 0xC0)
  {
    extra = 1;
    cp = lead & 0x1Fu;
  }
  else if ((lead & 0xF0) == 0xE0)
  {
    extra = 2;
    cp = lead & 0x0Fu;
  }
  else if ((lead & 0xF8) == 0xF0)
  {
    extra = 3;
    cp = lead & 0x07u;
  }
  else
  {
    ++index;
    return 0xFFFD;
  }
  if (index + extra >= text.size())
  {
    ++index;
    return 0xFFFD;
  }
  for (unsigned i = 1; i <= extra; ++i)
  {
    const unsigned char next = (unsigned char)text[index + i];
    if ((next & 0xC0) != 0x80)
    {
      ++index;
      return 0xFFFD;
    }
    cp = (cp << 6) | (next & 0x3Fu);
  }
  index += extra + 1;
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
    return 0xFFFD;
  return cp;
}

// ISO8859-5 keeps Cyrillic in codepoint order: U+0410..U+044F map to 0xB0..0xEF.
inline char Iso88595Byte(unsigned cp)
{
  if (cp >= 0x0410 && cp <= 0x044F)
    return (char)(0xB0 + (cp - 0x0410));
  if (cp == 0x0401)
    return (char)0xA1;
  if (cp == 0x0451)
    return (char)0xF1;
  if (cp == 0x2116)
    return (char)0xAC;
  return 0;
}

// KOI8-R is not ordered, so the two blocks are spelled out (32 bytes each).
inline char Koi8RByte(unsigned cp)
{
  static const char upper[32] = {
      (char)0xE1, (char)0xE2, (char)0xF7, (char)0xE7, (char)0xE4, (char)0xE5, (char)0xF6, (char)0xFA,
      (char)0xE9, (char)0xEA, (char)0xEB, (char)0xEC, (char)0xED, (char)0xEE, (char)0xEF, (char)0xF0,
      (char)0xF2, (char)0xF3, (char)0xF4, (char)0xF5, (char)0xE6, (char)0xE8, (char)0xE3, (char)0xFE,
      (char)0xFB, (char)0xFD, (char)0xFF, (char)0xF9, (char)0xF8, (char)0xFC, (char)0xE0, (char)0xF1};
  static const char lower[32] = {
      (char)0xC1, (char)0xC2, (char)0xD7, (char)0xC7, (char)0xC4, (char)0xC5, (char)0xD6, (char)0xDA,
      (char)0xC9, (char)0xCA, (char)0xCB, (char)0xCC, (char)0xCD, (char)0xCE, (char)0xCF, (char)0xD0,
      (char)0xD2, (char)0xD3, (char)0xD4, (char)0xD5, (char)0xC6, (char)0xC8, (char)0xC3, (char)0xDE,
      (char)0xDB, (char)0xDD, (char)0xDF, (char)0xD9, (char)0xD8, (char)0xDC, (char)0xC0, (char)0xD1};
  if (cp >= 0x0410 && cp <= 0x042F)
    return upper[cp - 0x0410];
  if (cp >= 0x0430 && cp <= 0x044F)
    return lower[cp - 0x0430];
  if (cp == 0x0401)
    return (char)0xB3;
  if (cp == 0x0451)
    return (char)0xA3;
  return 0;
}

// Punctuation that exists as UTF-8 but not in the 8-bit sets.
inline char CommonByte(unsigned cp)
{
  switch (cp)
  {
  case 0x00A0:
    return ' ';
  case 0x2010:
  case 0x2011:
  case 0x2012:
  case 0x2013:
  case 0x2014:
    return '-';
  case 0x2018:
  case 0x2019:
  case 0x201C:
  case 0x201D:
  case 0x00AB:
  case 0x00BB:
    return '"';
  case 0x2026:
    return '.';
  case 0x2116:
    return 'N';
  default:
    return 0;
  }
}

// Covers one code point with the given charset; unmapped characters become '?'.
inline char ToCharsetByte(unsigned cp, int charset)
{
  if (cp < 0x80)
    return (char)cp;
  if (charset == CharsetUnicode)
    return '?'; // never used: Unicode mode passes the UTF-8 bytes through
  if (charset == CharsetLatin)
    return cp < 0x100 ? (char)cp : '?';
  const char common = CommonByte(cp);
  if (common)
    return common;
  const char direct = charset == CharsetIso88595 ? Iso88595Byte(cp) : Koi8RByte(cp);
  return direct ? direct : '?';
}

// Converts the whole UTF-8 string into bytes the selected core font understands.
inline std::string Encode(const std::string &utf8, int charset)
{
  if (charset == CharsetUnicode)
    return utf8;
  std::string out;
  out.reserve(utf8.size());
  size_t index = 0;
  while (index < utf8.size())
    out.push_back(ToCharsetByte(NextCodePoint(utf8, index), charset));
  return out;
}
} // namespace sez7sfx

#endif