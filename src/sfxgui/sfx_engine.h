// Extraction driver shared by the graphical self-extractor front-ends.
#ifndef SEZ7_SFX_ENGINE_H
#define SEZ7_SFX_ENGINE_H

#include <string>

namespace sez7sfx
{
// Front-end hooks. Everything is called from the thread that runs Extract().
struct Ui
{
  virtual ~Ui() {}
  // Stable ASCII status code plus an argument the front-end may show.
  virtual void SetStatus(const char *code, const std::string &arg) = 0;
  virtual void Progress(unsigned long long done, unsigned long long total) = 0;
  // Process pending window events; keeps cancel responsive without threads.
  virtual void Pump() = 0;
  virtual bool Cancelled() = 0;
  // UTF-8 password, asked at most once; empty answer means "no password".
  virtual bool AskPassword(std::string &password) = 0;
};

struct Result
{
  enum Kind
  {
    Ok = 0,
    Cancelled = 1,
    Failed = 2
  } kind = Ok;
  // Stable ASCII code for the front-end: "open", "password", "exists", "unsafe",
  // "write", "corrupt", "limit", "dest", "temp", "move", "empty".
  std::string code;
  std::string arg;
  unsigned files = 0;
  unsigned long long bytes = 0;
};

// Unpacks the embedded 7z payload of archivePath into destDir. Existing files
// are never replaced: any name collision aborts before the first write.
Result Extract(const std::string &archivePath, const std::string &destDir, Ui *ui);
} // namespace sez7sfx

#endif