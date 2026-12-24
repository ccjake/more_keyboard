// Tray and pairing window, on a desktop of its own that nobody sees. Sync is
// never switched on, so no port is opened and nothing is announced.
#include <winsock2.h>
#include <windows.h>

#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#define private public  // for SyncApp::Impl
#include "../server/sync_app.h"
#undef private
#include "../server/sync_app.cpp"

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& name) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cout << "FAIL " << name << std::endl;
}

bool ownDesktop() {
  HWINSTA before = GetProcessWindowStation();
  HWINSTA station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
  if (!station || station == before || !SetProcessWindowStation(station)) return false;
  HDESK desk = CreateDesktopW(L"mk_test", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
  return desk && SetThreadDesktop(desk);
}

void pump(mk::win::SyncApp& app) {
  MSG m;
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
    if (app.dialogMessage(m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
}

std::wstring textOf(HWND w, int id) {
  wchar_t t[200] = {};
  GetDlgItemTextW(w, id, t, 200);
  return t;
}

// IsWindowVisible is always false on a desktop that nobody sees.
bool shown(HWND w) { return (GetWindowLongW(w, GWL_STYLE) & WS_VISIBLE) != 0; }

bool enabled(HWND w, int id) { return IsWindowEnabled(GetDlgItem(w, id)) != FALSE; }

void picture(HWND w, const std::string& file) {
  RECT r{};
  GetWindowRect(w, &r);
  const int width = r.right - r.left, height = r.bottom - r.top;
  BITMAPINFO info{};
  info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
  void* bits = nullptr;
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  HGDIOBJ old = SelectObject(dc, bmp);
  SendMessageW(w, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
  GdiFlush();
  const DWORD size = static_cast<DWORD>(width * height * 4);
  BITMAPFILEHEADER head{};
  head.bfType = 0x4D42;
  head.bfOffBits = sizeof(head) + sizeof(BITMAPINFOHEADER);
  head.bfSize = head.bfOffBits + size;
  std::ofstream out(file, std::ios::binary);
  out.write(reinterpret_cast<const char*>(&head), sizeof(head));
  out.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(BITMAPINFOHEADER));
  out.write(static_cast<const char*>(bits), size);
  SelectObject(dc, old);
  DeleteObject(bmp);
  DeleteDC(dc);
}

}  // namespace

int main(int argc, char** argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (!ownDesktop()) {
    std::cout << "SKIPPED: no desktop of its own\n";
    return 77;
  }
  wchar_t temp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, temp);
  const std::wstring folder = std::wstring(temp) + L"mk_sync_app_test." + std::to_wstring(GetCurrentProcessId());
  if (!CreateDirectoryW(folder.c_str(), nullptr)) return 2;
  {
    mk::win::SyncApp app(folder);
    auto& i = *app.impl_;
    pump(app);
    check(i.hwnd && !i.syncOn && !i.node && !i.discovery && !i.clipboard, "sync is off at first");
    check(!mk::win::fileExists(folder + L"\\devices"), "no identity before sync is switched on");
    i.writeSyncSetting(true);
    check(i.readSyncSetting(), "choice is stored");
    i.writeSyncSetting(false);
    check(!i.readSyncSetting(), "choice is stored again");


    // Settings window, while sync is off.
    app.showSettings();
    pump(app);
    HWND s = i.settingsHwnd;
    check(s && shown(s), "settings window is shown");
    check(SendDlgItemMessageW(s, mk::win::kSetSync, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "sync box is off");
    check(!enabled(s, mk::win::kSetWords) && !enabled(s, mk::win::kSetPair) && !enabled(s, mk::win::kSetAllow) &&
              !enabled(s, mk::win::kSetRemove) && !enabled(s, mk::win::kSetLeave),
          "nothing to do while sync is off");
    check(!textOf(s, mk::win::kSetHint).empty(), "a hint while sync is off");
    if (argc > 3) picture(s, argv[3]);
    app.showSettings();
    check(i.settingsHwnd == s && IsWindow(s), "only one settings window");
    check(!i.trayOn && !i.iconAdded && SendDlgItemMessageW(s, mk::win::kSetTray, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
          "no tray icon at first");
    SendDlgItemMessageW(s, mk::win::kSetTray, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(s, WM_COMMAND, MAKEWPARAM(mk::win::kSetTray, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(s, mk::win::kSetTray)));
    check(i.trayOn && i.readTraySetting(), "tray icon switched on and stored");
    SendDlgItemMessageW(s, mk::win::kSetTray, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(s, WM_COMMAND, MAKEWPARAM(mk::win::kSetTray, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(s, mk::win::kSetTray)));
    check(!i.trayOn && !i.iconAdded && !i.readTraySetting(), "tray icon switched off again");
    check(!app.englishPunct() && SendDlgItemMessageW(s, mk::win::kSetEnglishPunct, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
          "Chinese punctuation at first");
    SendDlgItemMessageW(s, mk::win::kSetEnglishPunct, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(s, WM_COMMAND, MAKEWPARAM(mk::win::kSetEnglishPunct, BN_CLICKED),
                 reinterpret_cast<LPARAM>(GetDlgItem(s, mk::win::kSetEnglishPunct)));
    check(app.englishPunct() && i.readEnglishPunctSetting(), "English punctuation switched on and stored");
    check(enabled(s, mk::win::kSetEnglishPunct), "punctuation box works while sync is off");
    {
      mk::win::SyncApp again(folder);
      check(again.englishPunct(), "English punctuation is read at start");
    }
    SendDlgItemMessageW(s, mk::win::kSetEnglishPunct, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(s, WM_COMMAND, MAKEWPARAM(mk::win::kSetEnglishPunct, BN_CLICKED),
                 reinterpret_cast<LPARAM>(GetDlgItem(s, mk::win::kSetEnglishPunct)));
    check(!app.englishPunct() && !i.readEnglishPunctSetting(), "English punctuation switched off again");

    // Languages.
    auto click = [&](UINT id, bool on) {
      SendDlgItemMessageW(s, static_cast<int>(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
      SendMessageW(s, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(s, static_cast<int>(id))));
    };
    auto ticked = [&](UINT id) { return SendDlgItemMessageW(s, static_cast<int>(id), BM_GETCHECK, 0, 0) == BST_CHECKED; };
    check(app.languages() == mk::Languages{true, true, false} && ticked(mk::win::kSetLangZh) &&
              ticked(mk::win::kSetLangDe) && !ticked(mk::win::kSetLangEn),
          "Chinese and German at first");
    click(mk::win::kSetLangEn, true);
    check(app.languages() == mk::Languages{true, true, true}, "English switched on");
    {
      mk::Languages told{};
      int calls = 0;
      mk::win::SyncApp again(folder, nullptr, [&](const mk::Languages& l) { told = l; ++calls; });
      check(calls == 1 && told == mk::Languages{true, true, true}, "languages are read and passed on at start");
    }
    click(mk::win::kSetLangZh, false);
    click(mk::win::kSetLangDe, false);
    check(app.languages() == mk::Languages{false, false, true}, "English alone");
    click(mk::win::kSetLangEn, false);
    check(app.languages() == mk::Languages{false, false, true} && ticked(mk::win::kSetLangEn) &&
              textOf(s, mk::win::kSetStatus).find(L"至少") != std::wstring::npos,
          "the last language stays on");
    click(mk::win::kSetLangZh, true);
    click(mk::win::kSetLangDe, true);
    click(mk::win::kSetLangEn, false);
    check(app.languages() == mk::Languages{true, true, false} && i.readLanguagesSetting() == app.languages(),
          "back to Chinese and German");
    // Double pinyin.
    check(!ticked(mk::win::kSetShuangpin) && i.readSchemeSetting() == mk::PinyinScheme::Full, "full pinyin at first");
    click(mk::win::kSetShuangpin, true);
    check(ticked(mk::win::kSetShuangpin) && i.readSchemeSetting() == mk::PinyinScheme::Xiaohe, "Xiaohe switched on and stored");
    {
      std::vector<mk::PinyinScheme> told;
      mk::win::SyncApp again(folder, nullptr, {}, [&](mk::PinyinScheme x) { told.push_back(x); });
      check(told == std::vector<mk::PinyinScheme>{mk::PinyinScheme::Xiaohe}, "the scheme is read and passed on at start");
    }
    click(mk::win::kSetShuangpin, false);
    check(!ticked(mk::win::kSetShuangpin) && i.readSchemeSetting() == mk::PinyinScheme::Full, "back to full pinyin");
    check(textOf(s, mk::win::kSetAbout).find(L"版本 ") != std::wstring::npos, "the version is shown");
    {  // nothing overlaps, everything is inside
      RECT all{};
      GetClientRect(s, &all);
      std::vector<RECT> rows;
      for (UINT id : {mk::win::kSetSync, mk::win::kSetSyncHint, mk::win::kSetImages, mk::win::kSetWords, mk::win::kSetSelf, mk::win::kSetTray, mk::win::kSetPhrasesLabel, mk::win::kSetPhrases, mk::win::kSetLearnedLabel, mk::win::kSetForget,
                      mk::win::kSetShuangpin, mk::win::kSetEnglishPunct, mk::win::kSetLangLabel, mk::win::kSetLangZh, mk::win::kSetLangDe,
                      mk::win::kSetLangEn, mk::win::kSetGroupBox, mk::win::kSetAddBox, mk::win::kSetStatus,
                      mk::win::kSetAbout, mk::win::kSetUpdate, mk::win::kSetTitleInput, mk::win::kSetTitleSync,
                      mk::win::kSetTitleDevices, mk::win::kSetMembers, mk::win::kSetFound, mk::win::kSetRemove,
                      mk::win::kSetLeave, mk::win::kSetPair, mk::win::kSetAllow, mk::win::kSetHint}) {
        RECT r{}, both{};
        GetWindowRect(GetDlgItem(s, static_cast<int>(id)), &r);
        MapWindowPoints(nullptr, s, reinterpret_cast<POINT*>(&r), 2);
        check(r.left >= 0 && r.top >= 0 && r.right <= all.right && r.bottom <= all.bottom && r.right > r.left,
              "inside the window: " + std::to_string(id));
        for (const RECT& other : rows) check(!IntersectRect(&both, &r, &other), "no overlap: " + std::to_string(id));
        rows.push_back(r);
      }
    }

    {  // phrases
      using namespace mk::win;
      std::unique_ptr<mk::sync::Crypto> crypto = makeCrypto();
      WordStore store(folder + L"\\words", std::string(32, 'a'), *crypto);
      SendMessageW(s, WM_COMMAND, MAKEWPARAM(kSetPhrases, BN_CLICKED), 0);
      check(i.phrasesHwnd && shown(i.phrasesHwnd) && !enabled(i.phrasesHwnd, kPhraseAdd), "nothing to add without a store");
      i.words = &store;
      SendMessageW(s, WM_COMMAND, MAKEWPARAM(kSetPhrases, BN_CLICKED), 0);
      pump(app);
      HWND p = i.phrasesHwnd;
      auto rows = [&] { return SendDlgItemMessageW(p, kPhraseList, LB_GETCOUNT, 0, 0); };
      auto press = [&](UINT id) { SendMessageW(p, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0); };
      auto add = [&](const wchar_t* code, const wchar_t* text) {
        SetDlgItemTextW(p, kPhraseCode, code);
        SetDlgItemTextW(p, kPhraseText, text);
        press(kPhraseAdd);
      };
      check(p && enabled(p, kPhraseAdd) && !enabled(p, kPhraseRemove) && rows() == 0, "empty list at first");
      add(L"1 a", L"x");
      check(rows() == 0 && textOf(p, kPhraseStatus).find(L"字母") != std::wstring::npos, "a code of letters and digits");
      add(L"dz", L"  ");
      check(rows() == 0 && !textOf(p, kPhraseStatus).empty() && textOf(p, kPhraseCode) == L"dz", "text is needed");
      add(L"dz", L"上海市浦东新区世纪大道 100 号");
      add(L" MFG ", L" Mit freundlichen Grüßen ");
      check(rows() == 2 && store.phrases().size() == 2 && store.phrases()[0].code == "mfg" &&
                store.phrases()[0].text == "Mit freundlichen Grüßen" && textOf(p, kPhraseCode).empty(),
            "added without the blanks around it");
      if (argc > 7) picture(p, argv[7]);
      SendDlgItemMessageW(p, kPhraseList, LB_SETCURSEL, 1, 0);
      SendMessageW(p, WM_COMMAND, MAKEWPARAM(kPhraseList, LBN_SELCHANGE), 0);
      check(enabled(p, kPhraseRemove), "a chosen one can be removed");
      store.addPhrase(mk::UserWords::phraseKey("neu", "x"));
      SendMessageW(p, WM_TIMER, kTimerSettings, 0);
      check(rows() == 3 && SendDlgItemMessageW(p, kPhraseList, LB_GETCURSEL, 0, 0) == 2, "the choice stays when one arrives");
      press(kPhraseRemove);
      check(rows() == 2 && store.phrases().size() == 2 && store.phrases()[1].code == "mfg" && !enabled(p, kPhraseRemove), "removed");
      SetFocus(GetDlgItem(p, kPhraseText));
      SetDlgItemTextW(p, kPhraseCode, L"ab");
      SetDlgItemTextW(p, kPhraseText, L"y");
      PostMessageW(GetDlgItem(p, kPhraseText), WM_KEYDOWN, VK_RETURN, 0);
      pump(app);
      check(rows() == 3, "enter adds");
      add(L"DZ2", L"北京市");
      check(rows() == 4 && store.phrases()[0].code == "dz2", "digits in a code");
      store.learn({mk::WordKey{mk::Lang::Chinese, "tang ping", "躺平"}});
      std::wstring asked;
      bool yes = false;
      i.answerForTests = [&](const wchar_t* text) {
        asked = text;
        return yes;
      };
      auto forget = [&] { SendMessageW(s, WM_COMMAND, MAKEWPARAM(kSetForget, BN_CLICKED), 0); };
      forget();
      check(!asked.empty() && store.liveTexts().size() == 1, "asks before the learned words go");
      yes = true;
      forget();
      check(store.liveTexts().empty() && store.phrases().size() == 4 &&
                textOf(s, kSetStatus).find(L"已初始化") != std::wstring::npos, "learned words gone, phrases stay");
      store.learn({mk::WordKey{mk::Lang::Chinese, "tang ping", "躺平"}});
      yes = false;
      press(kPhraseClear);
      check(rows() == 4, "asks before the phrases go");
      yes = true;
      check(enabled(p, kPhraseClear), "there is something to clear");
      press(kPhraseClear);
      check(rows() == 0 && store.phrases().empty() && store.liveTexts().size() == 1 && !enabled(p, kPhraseClear),
            "phrases gone, learned words stay");
      i.answerForTests = nullptr;
      RECT all{};
      GetClientRect(p, &all);
      std::vector<RECT> places;
      for (UINT id = kPhraseHint; id <= kPhraseClear; ++id) {
        RECT r{}, both{};
        GetWindowRect(GetDlgItem(p, static_cast<int>(id)), &r);
        MapWindowPoints(nullptr, p, reinterpret_cast<POINT*>(&r), 2);
        check(r.left >= 0 && r.top >= 0 && r.right <= all.right && r.bottom <= all.bottom && r.right > r.left, "phrases: inside");
        for (const RECT& other : places) check(!IntersectRect(&both, &r, &other), "phrases: no overlap " + std::to_string(id));
        places.push_back(r);
      }
      PostMessageW(p, WM_KEYDOWN, VK_ESCAPE, 0);
      pump(app);
      check(!shown(p) && shown(s), "escape closes only this window");
      i.words = nullptr;
      store.flush();
      DeleteFileW((folder + L"\\words").c_str());
    }

    {  // the steps of an update, without the network
      using mk::win::Updater;
      check(textOf(s, mk::win::kSetUpdate) == L"检查更新" && enabled(s, mk::win::kSetUpdate), "update button at first");
      auto tell = [&](Updater::Event event, int percent = 0) {
        auto* m = new Updater::Message;
        m->event = event;
        m->release.version = "9.8.7";
        m->release.size = 30716173;
        m->percent = percent;
        PostMessageW(i.hwnd, mk::win::kMsgUpdate, 0, reinterpret_cast<LPARAM>(m));
        pump(app);
      };
      tell(Updater::Event::UpToDate);
      check(textOf(s, mk::win::kSetStatus) == L"已经是最新版。" && textOf(s, mk::win::kSetUpdate) == L"检查更新", "nothing new");
      tell(Updater::Event::Available);
      check(textOf(s, mk::win::kSetUpdate) == L"下载 v9.8.7" && textOf(s, mk::win::kSetStatus).find(L"31 MB") != std::wstring::npos,
            "a new version can be downloaded");
      tell(Updater::Event::Progress, 42);
      check(textOf(s, mk::win::kSetUpdate) == L"下载中 42%", "progress");
      tell(Updater::Event::DownloadFailed);
      check(textOf(s, mk::win::kSetUpdate) == L"下载 v9.8.7" && enabled(s, mk::win::kSetUpdate), "again after a failure");
      tell(Updater::Event::Ready);
      check(textOf(s, mk::win::kSetUpdate) == L"安装 v9.8.7", "ready to install");
      if (argc > 5) picture(s, argv[5]);
      tell(Updater::Event::CheckFailed);
      check(textOf(s, mk::win::kSetUpdate) == L"检查更新", "check again");
    }

    // A node that does not run takes the answers.
    i.crypto = mk::win::makeCrypto();
    i.store = std::make_unique<mk::win::DeviceStore>(folder + L"\\devices", *i.crypto);
    i.node = std::make_unique<mk::win::SyncNode>(*i.crypto, *i.store, mk::win::SyncCallbacks{});
    const mk::sync::Device peer{std::string(32, 'a'), "Jürgens & 小明的手机"};


    // Settings window with sync on (a node that does not run).
    i.syncOn = true;
    i.found.clear();
    for (int n = 0; n < 3; ++n) {
      mk::win::FoundMsg f;
      f.device.id = std::string(32, static_cast<char>('b' + n));
      f.device.name = n == 0 ? "Jürgens & Laptop" : "设备";
      i.found[f.device.id] = f;
    }
    mk::win::FoundMsg self;
    self.device.id = i.store->self().device.id;
    i.found[self.device.id] = self;
    i.refreshSettings();
    pump(app);
    check(SendDlgItemMessageW(s, mk::win::kSetSync, BM_GETCHECK, 0, 0) == BST_CHECKED, "sync box is on");
    check(enabled(s, mk::win::kSetWords) && enabled(s, mk::win::kSetAllow), "sync on: words and allow");
    check(enabled(s, mk::win::kSetImages) && i.syncImagesOn && ticked(mk::win::kSetImages), "images are on at first");
    click(mk::win::kSetImages, false);
    check(!i.syncImagesOn && !i.readSyncImagesSetting() && !ticked(mk::win::kSetImages), "images switched off and stored");
    click(mk::win::kSetImages, true);
    check(i.syncImagesOn && i.readSyncImagesSetting(), "images switched on again");
    check(SendDlgItemMessageW(s, mk::win::kSetFound, LB_GETCOUNT, 0, 0) == 3, "found devices without this one");
    check(static_cast<std::size_t>(SendDlgItemMessageW(s, mk::win::kSetMembers, LB_GETCOUNT, 0, 0)) ==
              i.store->members().size(),
          "group members are listed");
    check(!enabled(s, mk::win::kSetPair) && !enabled(s, mk::win::kSetRemove), "nothing chosen yet");
    SendDlgItemMessageW(s, mk::win::kSetFound, LB_SETCURSEL, 0, 0);
    SendMessageW(s, WM_COMMAND, MAKEWPARAM(mk::win::kSetFound, LBN_SELCHANGE),
                 reinterpret_cast<LPARAM>(GetDlgItem(s, mk::win::kSetFound)));
    check(enabled(s, mk::win::kSetPair), "a chosen device can be added");
    i.refreshSettings();
    check(SendDlgItemMessageW(s, mk::win::kSetFound, LB_GETCURSEL, 0, 0) == 0 && enabled(s, mk::win::kSetPair),
          "the choice survives a refresh");
    if (argc > 4) picture(s, argv[4]);
    if (argc > 6) {
      i.theme = mk::win::makeTheme(!i.theme.dark);
      for (HBRUSH* b : {&i.pageBrush, &i.surfaceBrush}) DeleteObject(*b);
      i.pageBrush = CreateSolidBrush(i.theme.page);
      i.surfaceBrush = CreateSolidBrush(i.theme.surface);
      picture(s, argv[6]);
      i.applyTheme(s);
    }
    i.syncOn = false;
    i.found.clear();
    SendMessageW(s, WM_CLOSE, 0, 0);
    pump(app);
    check(!i.settingsHwnd || !shown(i.settingsHwnd), "settings window closes");
    app.showSettings();
    check(i.settingsHwnd && shown(i.settingsHwnd), "settings window opens again");

    i.showPairing(7, "012345", peer);
    pump(app);
    HWND w = i.pairHwnd;
    check(w && shown(w), "window is shown");
    check(textOf(w, 602) == L"012 345" && textOf(w, 601).find(L"Jürgens & 小明的手机") != std::wstring::npos,
          "code and name");
    check(LOWORD(SendMessageW(w, DM_GETDEFID, 0, 0)) == mk::win::kPairDiff, "safe answer is the default");
    if (argc > 1) picture(w, argv[1]);
    SendMessageW(w, WM_COMMAND, mk::win::kPairSame, 0);
    check(i.pairAnswered && !enabled(w, mk::win::kPairSame) && !enabled(w, mk::win::kPairDiff) &&
              textOf(w, 603) == L"请在另一台设备上也确认", "only one answer");
    i.onPairEnded(6, true);
    check(i.pairHwnd == w, "end of another pairing");
    i.onPairEnded(7, true);
    check(!i.pairHwnd && !IsWindow(w), "window closes at the end");

    i.showPairing(8, "999999", {std::string(32, 'a'), std::string(128, 'W')});
    w = i.pairHwnd;
    check(w && !i.pairAnswered && enabled(w, mk::win::kPairSame), "next pairing starts afresh");
    if (argc > 2) picture(w, argv[2]);
    PostMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
    pump(app);
    check(i.pairAnswered, "escape is an answer");
    i.showPairing(9, "111111", peer);
    check(!IsWindow(w), "only one window");
    SendMessageW(i.pairHwnd, WM_CLOSE, 0, 0);
    check(i.pairAnswered && !shown(i.pairHwnd), "closing is an answer");

    // Devices on the network.
    for (int n = 0; n < 100; ++n) {
      mk::win::FoundMsg m;
      m.device.id = std::to_string(n);
      if (n < 3) m.at -= mk::win::kForgetMs + 1;
      i.found[m.device.id] = m;
    }
    i.forgetOld();
    check(i.found.size() == 97, "old devices are forgotten");
    // Messages that nobody has read yet must be freed.
    auto* text = new mk::win::TextMsg;
    text->text = "x";
    check(mk::win::postOwned(i.hwnd, mk::win::kMsgText, text), "message");
    i.stopSync();
    MSG m;
    check(!PeekMessageW(&m, i.hwnd, mk::win::kMsgFound, mk::win::kMsgNet, PM_NOREMOVE) && !i.pairHwnd && !i.node,
          "everything stops");
    check(i.settingsHwnd && SendDlgItemMessageW(i.settingsHwnd, mk::win::kSetSync, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
          "settings window follows when sync stops");
    SendMessageW(i.hwnd, i.taskbarCreated, 0, 0);
  }
  DeleteFileW((folder + L"\\settings.ini").c_str());
  DeleteFileW((folder + L"\\devices").c_str());
  check(RemoveDirectoryW(folder.c_str()) != FALSE, "no files are left behind");
  std::cout << checks - failures << "/" << checks << " checks passed\n";
  return failures == 0 ? 0 : 1;
}
