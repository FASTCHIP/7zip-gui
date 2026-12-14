// Entry-name policy for the graphical self-extractor.
// Free of 7-Zip and platform headers so the portable test build can check it.
#ifndef SEZ7_SFX_PATHS_H
#define SEZ7_SFX_PATHS_H

#include <string>
#include <vector>

namespace sez7sfx
{
struct NameVerdict
{
  bool ok = true;
  // Stable ASCII code; the front-end translates it.
  const char *reason = "";
  std::vector<std::string> parts;
};

inline bool IsWindowsDeviceName(const std::string &component)
{
  std::string stem;
  for (char c : component)
  {
    if (c == '.')
      break;
    stem += (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
  }
  while (!stem.empty() && stem.back() == ' ')
    stem.pop_back();
  if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
    return true;
  if (stem.size() == 4 && stem[3] >= '1' && stem[3] <= '9'
      && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0))
    return true;
  return false;
}

// Rejects absolute paths, parent steps, empty components, control bytes,
// device names and platform-specific traps before anything touches the disk.
inline NameVerdict CheckEntryName(const std::string &name, bool windowsRules)
{
  NameVerdict v;
  if (name.empty())
  {
    v.ok = false;
    v.reason = "empty";
    return v;
  }
  std::string norm = name;
  if (windowsRules)
  {
    for (char &c : norm)
      if (c == '\\')
        c = '/';
  }
  // A trailing slash only marks a directory entry.
  while (norm.size() > 1 && norm.back() == '/')
    norm.pop_back();
  if (norm.empty())
  {
    v.ok = false;
    v.reason = "empty";
    return v;
  }
  if (norm[0] == '/')
  {
    v.ok = false;
    v.reason = "absolute";
    return v;
  }
  if (windowsRules && norm.size() >= 2 && norm[1] == ':')
  {
    v.ok = false;
    v.reason = "absolute";
    return v;
  }
  if (norm.size() > 3800)
  {
    v.ok = false;
    v.reason = "long";
    return v;
  }
  size_t start = 0;
  for (;;)
  {
    const size_t pos = norm.find('/', start);
    const std::string part = norm.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
    if (part.empty())
    {
      v.ok = false;
      v.reason = "separator";
      return v;
    }
    if (part == ".")
    {
      v.ok = false;
      v.reason = "dot";
      return v;
    }
    if (part == "..")
    {
      v.ok = false;
      v.reason = "parent";
      return v;
    }
    if (part.size() > 200)
    {
      v.ok = false;
      v.reason = "long";
      return v;
    }
    for (unsigned char c : part)
    {
      if (c < 0x20 || c == 0x7f)
      {
        v.ok = false;
        v.reason = "control";
        return v;
      }
      if (c == '\\' && !windowsRules)
      {
        v.ok = false;
        v.reason = "backslash";
        return v;
      }
      if (windowsRules && (c == ':' || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*'))
      {
        v.ok = false;
        v.reason = "invalid";
        return v;
      }
    }
    if (windowsRules)
    {
      if (IsWindowsDeviceName(part))
      {
        v.ok = false;
        v.reason = "device";
        return v;
      }
      if (part.back() == ' ' || part.back() == '.')
      {
        v.ok = false;
        v.reason = "trailing";
        return v;
      }
    }
    v.parts.push_back(part);
    if (pos == std::string::npos)
      break;
    start = pos + 1;
  }
  return v;
}

// Destination directory the archive may be unpacked into. Windows paths are
// absolute only when they start with a drive letter or a UNC prefix.
inline NameVerdict CheckDestination(const std::string &path, bool windowsRules = false)
{
  NameVerdict v;
  if (path.empty())
  {
    v.ok = false;
    v.reason = "empty";
    return v;
  }
  if (windowsRules)
  {
    const bool letter = ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'));
    const bool drive = path.size() >= 3 && letter && path[1] == ':' &&
                       (path[2] == '\\' || path[2] == '/');
    const bool unc = path.size() > 2 && (path[0] == '\\' || path[0] == '/') &&
                     (path[1] == '\\' || path[1] == '/');
    if (!drive && !unc)
    {
      v.ok = false;
      v.reason = "relative";
      return v;
    }
  }
  else if (path[0] != '/')
  {
    v.ok = false;
    v.reason = "relative";
    return v;
  }
  for (unsigned char c : path)
  {
    if (c < 0x20 || c == 0x7f)
    {
      v.ok = false;
      v.reason = "control";
      return v;
    }
  }
  if (path.size() > 3800)
  {
    v.ok = false;
    v.reason = "long";
  }
  return v;
}
} // namespace sez7sfx

#endif