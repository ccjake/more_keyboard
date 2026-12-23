<div align="center">

<img src="docs/images/icon.png" width="96" alt="">

# multi_keyboard

多元输入法

[中文](README.md) · English

**An input method for Windows and Android: type Chinese, German and English without switching**

[![build](https://github.com/ccjake/multi_keyboard/actions/workflows/build.yml/badge.svg)](https://github.com/ccjake/multi_keyboard/actions/workflows/build.yml)
[![release](https://img.shields.io/github/v/release/ccjake/multi_keyboard)](https://github.com/ccjake/multi_keyboard/releases/latest)
[![license](https://img.shields.io/github/license/ccjake/multi_keyboard)](LICENSE)

[Download](https://github.com/ccjake/multi_keyboard/releases/latest) · [Installation](#installation) · [Architecture (Chinese)](docs/ARCHITECTURE.md) · [Acknowledgements](#acknowledgements)

</div>

The app itself is in Chinese. Its name in Windows and Android is 多元输入法.

| Feature | Windows | Android |
|---|:---:|:---:|
| [Mixed languages](#mixed-languages) | ✓ | ✓ |
| [Clipboard sync](#clipboard-sync) | ✓ | ✓ |
| [Modifier key](#modifier-key) | | ✓ |
| [Offline voice input](#offline-voice-input) | | ✓ |

## Mixed languages

**Type German right on the Chinese keyboard.** Every key press looks in all the languages you have turned on and merges the results into one list of candidates. There is no "current language", so there is nothing to switch.

<img src="docs/images/mixed.gif" width="360" alt="Typing womenjintianqu, backerei, mai and brotchen gives “我们今天去Bäckerei 买Brötchen”">

- **No special keys for umlauts**: `backerei` gives Bäckerei, `schon` and `schoen` both give schön, and nouns get their capital letter.
- **Candidates follow the context**: German words come first after German text, Chinese words after Chinese text.
- **Whole sentences, abbreviations and typos in pinyin**: `zm` gives 怎么, `nihoa` gives 你好.
- Chinese and German are on at first. Turn on English under 候选语言 (candidate languages) in the settings.

## Clipboard sync

**Copy on the computer, paste on the phone, and the other way round.** Windows and Android devices in one group share the text and images you copy while they are on the same Wi-Fi.

<img src="docs/images/sync.gif" width="720" alt="A code copied on Windows appears in the candidate bar of the phone and is pasted with a tap; then a web address copied on the phone is pasted on Windows">

- **No server**: everything goes directly over the local network and is encrypted.
- **More than two devices**: compare a 6-digit number with any one device of the group, and the new device syncs with all of them. Up to 33 devices.
- **One tap to paste on the phone**: what arrives is shown in the candidate bar. Tap ▾ to pick only some of its words.
- **Catches up**: a device that reconnects gets what was copied last.
- Images can have up to 10 MB. Content marked as sensitive, for example by a password manager, is not sent.
- Off at first. Turn it on on every device.

## Modifier key

**Hold <kbd>⌘</kbd> and the keyboard gets a layer of shortcuts**, with no more long presses on text or dragging the cursor.

<img src="docs/images/modifier.gif" width="360" alt="Holding the modifier key and sliding moves the cursor and selects text, which is then copied, pasted three times and selected">

| While holding ⌘ | Effect |
|---|---|
| Slide off the key | The cursor follows your finger and moves as far as it does |
| Tap <kbd>Q</kbd>, then slide | Selects text |
| Tap <kbd>A</kbd> | Select all |
| Tap <kbd>C</kbd> | Copy |
| Tap <kbd>V</kbd> | Paste; keep holding ⌘ to paste again |

You can change what each letter does in the settings, also to cut, undo, redo or an emoji.

## Offline voice input

**Hold the space bar and speak, let go to finish.** Recognition runs entirely on the phone. Recordings are neither uploaded nor stored. The recording below was made in airplane mode.

<img src="docs/images/voice.gif" width="360" alt="In airplane mode, text appears while speaking with the space bar held; a question mark is added after letting go">

- **Text appears while you speak**, in Chinese, English or both mixed. German is not supported yet.
- **Listens a second time after you let go**: a more accurate model goes over the whole recording and prefers your own phrases and the words you use. Needs 6 GB of memory.
- **Adds missing punctuation**: commas, full stops and question marks.
- The voice models are not part of the app. Download them once under 语音输入 (voice input) in the settings: 335 MB, or 199 MB on phones with less than 6 GB of memory. After that no network is needed.

## Other features

- **Learned words and your own phrases**: words you have chosen move up, any candidate can be put first, and text you need often can get a code such as `dz1` or `123`. All of them sync within the device group, and you can reset the dictionary at any time.
- **Privacy**: what you type is never logged. The network is used only for clipboard sync, when you check for updates, and to download the voice models.
- **Looks**: follows the light and dark theme of the system. On Android you can set the height of the keyboard, vibration, a number row, and QWERTY or QWERTZ.

## Installation

Download from [Releases](https://github.com/ccjake/multi_keyboard/releases/latest).

**Windows (64-bit)**

1. Run `more_keyboard-windows-x64-<version>-setup.exe` and choose Yes when Windows asks. It installs over an earlier version and keeps your words and paired devices.
2. In Settings > Time & language > Language & region, open the language options of Chinese or German and add 多元输入法 under Keyboards.

The setup is not code-signed, so Windows may warn about an unknown publisher. Uninstall it under Installed apps. 32-bit programs are not supported yet.

**Android (8.0 or later, 64-bit)**

1. Install `more_keyboard-android-<version>.apk`.
2. Open the app and follow the steps to enable and select 多元输入法.

**Turning on clipboard sync**

1. Turn on 剪贴板同步 (clipboard sync) on both devices: on Windows, click ⚙ at the right of the candidate bar; on Android it is under 设备组 (device group) in the settings.
2. Choose 允许加入 (allow joining) on one device, select it on the other one and add it. Check that both show the same 6 digits.

## Building from source

The core is C++17 without platform dependencies, shared by Windows and Android.

```sh
# Windows: in the x64 command prompt of Visual Studio
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build

# Android: the SDK and NDK versions are in the architecture document
cd android && ./gradlew assembleDebug
```

The design and the measurements are described in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), in Chinese.

## Acknowledgements

multi_keyboard is built on these open source projects. Thanks to their authors and contributors.

**Dictionaries and language model**

| Project | Used for | License |
|---|---|---|
| [rime-ice](https://github.com/iDvel/rime-ice) | Chinese dictionary | GPL-3.0 |
| [rime-pinyin-simp](https://github.com/rime/rime-pinyin-simp) | Chinese word frequencies, from the Android Open Source Project's pinyin input method | Apache-2.0 |
| [libime](https://github.com/fcitx/libime) (fcitx5) | Chinese language model, for whole sentences | LGPL-2.1-or-later |
| [FrequencyWords](https://github.com/hermitdave/FrequencyWords) | German and English word frequencies, based on [OpenSubtitles](http://www.opensubtitles.org/) and [OPUS](https://opus.nlpl.eu/) | CC BY-SA 4.0 |
| [german-wordlist](https://github.com/enz/german-wordlist) | German spelling | CC0 1.0 |
| [SCOWL](http://wordlist.aspell.net/) and [Hunspell dictionaries](https://github.com/wooorm/dictionaries) | English spelling | [SCOWL license](data/dict/README.md#englishtsv) |

**Voice input**

| Project | Used for | License |
|---|---|---|
| [X-ASR-zh-en](https://huggingface.co/GilgameshWind/X-ASR-zh-en) | Speech recognition models | Apache-2.0 |
| [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx) | Runs the models on the phone and hosts their downloads | Apache-2.0 |
| [CT-Transformer](https://modelscope.cn/models/iic/punc_ct-transformer_zh-cn-common-vocab272727-pytorch) ([FunASR](https://github.com/modelscope/FunASR)) | Punctuation model | Apache-2.0 |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) | Inference engine used by sherpa-onnx | MIT |

Thanks also to [Tatoeba](https://tatoeba.org/) for its sentences, and to AISHELL-1, Common Voice, WenetSpeech and ASCEND for their public recordings. They were used to measure accuracy and are not part of this project.

The sources, versions and changes of the dictionaries are listed in [data/dict/README.md](data/dict/README.md).

## License

The program is licensed under [GPL-3.0](LICENSE). The German and English dictionaries are licensed under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/).
