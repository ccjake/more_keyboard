// Reading GitHub's answer. "mk_update_test --network" also asks GitHub and downloads the latest setup.
#include "../server/update.h"

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

using namespace mk::win;

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << std::endl;
}

const std::string kHash(64, 'a');

std::string answer(const std::string& tag, const std::string& url, const std::string& digest, const std::string& size) {
  return R"({"url":"x","author":{"login":"a","list":[1,{"b":null}]},"tag_name":")" + tag +
         R"(","draft":false,"assets":[{"name":"other.apk","size":5,"digest":null},{"name":"more_keyboard-windows-x64-)" +
         tag.substr(1) + R"(-setup.exe","uploader":{"id":1},"digest":")" + digest + R"(","size":)" + size +
         R"(,"browser_download_url":")" + url + R"("}],"body":"\"tag_name\":\"v9.9.9\" \u4e2d } ] \\"})";
}

void parsing() {
  const std::string url =
      "https://github.com/ccjake/multi_keyboard/releases/download/v1.2.3/more_keyboard-windows-x64-1.2.3-setup.exe";
  const std::string good = answer("v1.2.3", url, "sha256:" + kHash, "1000");
  Release r;
  check(parseRelease(good, r) && r.version == "1.2.3" && r.url == url && r.sha256 == kHash && r.size == 1000, "a release");
  const std::string before =
      "https://github.com/ccjake/more_keyboard/releases/download/v1.2.3/more_keyboard-windows-x64-1.2.3-setup.exe";
  check(parseRelease(answer("v1.2.3", before, "sha256:" + kHash, "1000"), r) && r.url == before, "the earlier repository name");
  for (std::size_t n = 0; n < good.size(); ++n) {
    if (parseRelease(good.substr(0, n), r)) check(false, "cut at " + std::to_string(n));
  }
  check(!parseRelease(answer("v1.2.3", "https://example.com/more_keyboard-windows-x64-1.2.3-setup.exe", "sha256:" + kHash, "1000"), r),
        "a setup from somewhere else");
  check(!parseRelease(answer("v1.2.3", url, "md5:1", "1000"), r), "no checksum");
  check(!parseRelease(answer("v1.2.3", url, "sha256:" + std::string(64, 'x'), "1000"), r), "damaged checksum");
  check(!parseRelease(answer("v1.2.3", url, "sha256:" + kHash, "0"), r) &&
            !parseRelease(answer("v1.2.3", url, "sha256:" + kHash, "999999999"), r),
        "strange sizes");
  check(!parseRelease(answer("v1.2", url, "sha256:" + kHash, "1000"), r), "strange version");
  check(!parseRelease(std::string(100000, '['), r) && !parseRelease("", r), "not a release");
}

void versions() {
  check(isNewer("0.10.0", "0.9.9") && isNewer("1.0.0", "0.99.99") && isNewer("0.9.1", "0.9.0"), "newer");
  check(!isNewer("0.9.0", "0.9.0") && !isNewer("0.9.0", "0.10.0"), "not newer");
  check(isNewer("0.1.0", "dev") && !isNewer("dev", "0.1.0") && !isNewer("1.2.3x", "0.1.0"), "not a version");
}

std::unique_ptr<Updater::Message> wait(HWND hwnd, Updater::Event skip) {
  for (;;) {
    if (MsgWaitForMultipleObjects(0, nullptr, FALSE, 120000, QS_ALLINPUT) == WAIT_TIMEOUT) return nullptr;
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message != WM_APP) continue;
      std::unique_ptr<Updater::Message> m(reinterpret_cast<Updater::Message*>(msg.lParam));
      if (m->event != skip) return m;
    }
  }
  (void)hwnd;
}

void network() {
  HWND hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  const std::filesystem::path folder =
      std::filesystem::temp_directory_path() / (L"mk_update_test." + std::to_wstring(GetCurrentProcessId()));
  {
    Updater newest(hwnd, WM_APP, "999.0.0");
    newest.check();
    auto m = wait(hwnd, Updater::Event::Progress);
    check(m && m->event == Updater::Event::UpToDate, "nothing newer");
    Updater old(hwnd, WM_APP, "0.0.1");
    old.check();
    m = wait(hwnd, Updater::Event::Progress);
    check(m && m->event == Updater::Event::Available, "a newer version");
    if (!m || m->event != Updater::Event::Available) return;
    std::cout << "latest: " << m->release.version << ", " << m->release.size << " bytes\n";
    Release release = m->release;
    old.download(release, folder.wstring());
    m = wait(hwnd, Updater::Event::Progress);
    check(m && m->event == Updater::Event::Ready && std::filesystem::file_size(m->installer) == release.size,
          "downloaded");
    release.sha256 = kHash;
    old.download(release, folder.wstring());
    m = wait(hwnd, Updater::Event::Progress);
    check(m && m->event == Updater::Event::DownloadFailed && std::filesystem::is_empty(folder),
          "a setup with another checksum is not kept");
    old.download(release, folder.wstring());  // the end does not wait
  }
  DestroyWindow(hwnd);
  Sleep(3000);
  std::error_code ec;
  std::filesystem::remove_all(folder, ec);
}

}  // namespace

int main(int argc, char** argv) {
  parsing();
  versions();
  if (argc > 1 && std::string(argv[1]) == "--network") network();
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
