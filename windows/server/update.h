// Looks for a newer release on GitHub and downloads its Windows package. Nothing
// is sent or asked before the user presses the button in the settings window.
#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace mk::win {

struct Release {
  std::string version;  // "0.9.0"
  std::string url;      // of the Windows package, always in this project's releases
  std::string sha256;   // 64 lower case hex digits
  std::uint64_t size = 0;
};

// The answer of GitHub's "latest release". False if it is not a release of this
// project with a Windows package and a checksum.
bool parseRelease(std::string_view json, Release& out);

// Compares "major.minor.patch"; anything else, such as "dev", is older than every release.
bool isNewer(std::string_view version, std::string_view than);

class Updater {
 public:
  enum class Event { UpToDate, Available, Progress, Ready, CheckFailed, DownloadFailed };
  struct Message {
    Event event = Event::CheckFailed;
    Release release;
    int percent = 0;
    std::wstring installer;  // Ready: install.cmd of the unpacked package
  };

  // Messages arrive at `hwnd` as `message`, lParam: a Message* the receiver deletes.
  Updater(HWND hwnd, UINT message, std::string currentVersion);
  ~Updater();  // does not wait for the network; no message comes afterwards
  void check();
  void download(const Release& release, const std::wstring& folder);  // emptied first
  Updater(const Updater&) = delete;
  Updater& operator=(const Updater&) = delete;

 private:
  struct State;
  std::shared_ptr<State> state_;
  std::string current_;
};

}  // namespace mk::win
