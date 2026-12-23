<div align="center">

<img src="docs/images/icon.png" width="96" alt="">

# 多元输入法

multi_keyboard

中文 · [English](README.en.md)

**Windows 和安卓输入法：中文、德语、英语不切换就能混输**

[![build](https://github.com/ccjake/multi_keyboard/actions/workflows/build.yml/badge.svg)](https://github.com/ccjake/multi_keyboard/actions/workflows/build.yml)
[![release](https://img.shields.io/github/v/release/ccjake/multi_keyboard)](https://github.com/ccjake/multi_keyboard/releases/latest)
[![license](https://img.shields.io/github/license/ccjake/multi_keyboard)](LICENSE)

[下载最新版](https://github.com/ccjake/multi_keyboard/releases/latest) · [安装](#安装) · [架构说明](docs/ARCHITECTURE.md) · [致谢](#致谢)

</div>

| 功能 | Windows | 安卓 |
|---|:---:|:---:|
| [多语言混输](#多语言混输) | ✓ | ✓ |
| [剪贴板同步](#剪贴板同步) | ✓ | ✓ |
| [修饰键](#修饰键) | | ✓ |
| [离线语音输入](#离线语音输入) | | ✓ |

## 多语言混输

**在中文键盘上直接打德语。** 每次按键同时查询所有打开的语言，结果合并成一个候选列表，没有“当前语言”，也就不用切换。

<img src="docs/images/mixed.gif" width="360" alt="连续输入 womenjintianqu、backerei、mai、brotchen，得到“我们今天去Bäckerei 买Brötchen”">

- **变音字母不用特意打**：`backerei` 得到 Bäckerei，`schon` 和 `schoen` 都能得到 schön，名词的大写自动补上。
- **候选跟着上下文走**：光标前是德语时德语词靠前，是中文时中文靠前。
- **中文整句、简拼和纠错**：`zm` 得到「怎么」，`nihoa` 得到「你好」。
- 默认打开中文和德语，英语可以在设置的「候选语言」里勾选。

## 剪贴板同步

**电脑上复制，手机上粘贴，反过来也一样。** 同一 Wi-Fi 下，设备组里的 Windows 和安卓设备互相同步复制的文字和图片。

<img src="docs/images/sync.gif" width="720" alt="在 Windows 上复制取件码，手机的候选栏里出现它，点一下粘贴；再在手机上复制网址，在 Windows 上粘贴">

- **不经过服务器**：只在局域网里直接传送，全程加密。
- **支持多台设备**：新设备和组里任意一台核对一次 6 位数字，就能和全组同步，最多 33 台。
- **手机上点一下就粘贴**：收到的内容出现在候选栏里，点 ▾ 还可以只挑其中几个字或词。
- **断线会补发**：设备重新连上时，会收到最近一次复制的内容。
- 图片最大 10 MB。标记为敏感的内容（例如密码管理器复制的）不会发送。
- 默认关闭，要在每台设备上打开。

## 修饰键

**按住 <kbd>⌘</kbd>，键盘就多出一层快捷操作**，不用再长按文字、拖动光标。

<img src="docs/images/modifier.gif" width="360" alt="按住修饰键滑动来移动光标、选中文字，再复制、连续粘贴三次、全选">

| 按住 ⌘ 时 | 作用 |
|---|---|
| 手指滑出按键 | 光标跟着手指走，手指滑多远，光标就走多远 |
| 点 <kbd>Q</kbd> 再滑动 | 选中文字 |
| 点 <kbd>A</kbd> | 全选 |
| 点 <kbd>C</kbd> | 复制 |
| 点 <kbd>V</kbd> | 粘贴，按住 ⌘ 可以连续粘贴 |

每个字母的功能都可以在设置里改，还能设为剪切、撤销、重做或一个表情。

## 离线语音输入

**按住空格说话，松开结束。** 识别全部在手机上进行，录音不上传也不保存。下面的动图是在飞行模式下录的。

<img src="docs/images/voice.gif" width="360" alt="飞行模式下按住空格说话，文字边说边出现，松开后补上问号">

- **边说边出字**，支持中文、英语和中英混说，暂不支持德语。
- **松手后再听一遍**：用更准的模型重新识别整段话，并优先选用你的自造词和学过的词。需要 6 GB 内存。
- **自动补标点**：补上漏掉的逗号、句号和问号。
- 语音模型不在安装包里，要先在设置的「语音输入」里联网下载一次（共 335 MB，内存不到 6 GB 的手机是 199 MB），之后不再需要网络。

## 其他功能

- **学习和自造词**：选过的词会靠前，也可以把候选“放到首位”，或者给常用的文字设一个匹配码，例如 `dz1` 或 `123`。这些词会在设备组里同步，也可以随时把词库恢复成原来的样子。
- **隐私**：输入内容不写日志。只有剪贴板同步、点击“检查更新”和下载语音模型时才使用网络。
- **外观**：跟随系统的浅色和深色。安卓上可以调键盘高度、按键震动、数字行和 QWERTY / QWERTZ 布局。

## 安装

从 [Releases](https://github.com/ccjake/multi_keyboard/releases/latest) 下载。

**Windows（64 位）**

1. 运行 `more_keyboard-windows-x64-<版本>-setup.exe`，在 Windows 的提示里选“是”。已经装了旧版的直接覆盖，词库和配对都会保留。
2. 在“设置 > 时间和语言 > 语言和区域”里，打开中文或德语的“语言选项”，在“键盘”里添加“多元输入法”。

安装程序没有代码签名，Windows 可能提示“未知发布者”。卸载在 Windows 的“已安装的应用”里。目前不能在 32 位程序里使用。

**安卓（8.0 起，64 位）**

1. 安装 `more_keyboard-android-<版本>.apk`。
2. 打开应用，按提示启用并选择“多元输入法”。

**打开剪贴板同步**

1. 在两台设备上都打开「剪贴板同步」：Windows 点候选栏右边的 ⚙，安卓在设置的「设备组」里。
2. 在一台设备上选「允许加入」，在另一台上选中它并添加，核对两边的 6 位数字。

## 从源码构建

核心是没有平台依赖的 C++17，Windows 和安卓共用。

```sh
# Windows：在 Visual Studio 的 x64 命令行里
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build

# 安卓：需要的 SDK 和 NDK 版本见架构说明
cd android && ./gradlew assembleDebug
```

各部分的设计和测量结果见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

## 致谢

多元输入法建立在这些开源项目之上，感谢它们的作者和贡献者。

**词库和语言模型**

| 项目 | 用在哪里 | 许可证 |
|---|---|---|
| [雾凇拼音 rime-ice](https://github.com/iDvel/rime-ice) | 中文词库 | GPL-3.0 |
| [rime-pinyin-simp](https://github.com/rime/rime-pinyin-simp) | 中文词频，源自安卓开源拼音输入法 | Apache-2.0 |
| [libime](https://github.com/fcitx/libime)（fcitx5） | 中文语言模型，用于整句输入 | LGPL-2.1-or-later |
| [FrequencyWords](https://github.com/hermitdave/FrequencyWords) | 德语和英语词频，数据来自 [OpenSubtitles](http://www.opensubtitles.org/) 和 [OPUS](https://opus.nlpl.eu/) | CC BY-SA 4.0 |
| [german-wordlist](https://github.com/enz/german-wordlist) | 德语拼写 | CC0 1.0 |
| [SCOWL](http://wordlist.aspell.net/) 和 [Hunspell 词典](https://github.com/wooorm/dictionaries) | 英语拼写 | [SCOWL 许可](data/dict/README.md#englishtsv) |

**语音输入**

| 项目 | 用在哪里 | 许可证 |
|---|---|---|
| [X-ASR-zh-en](https://huggingface.co/GilgameshWind/X-ASR-zh-en) | 语音识别模型 | Apache-2.0 |
| [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx) | 在手机上运行模型，并提供模型下载 | Apache-2.0 |
| [CT-Transformer](https://modelscope.cn/models/iic/punc_ct-transformer_zh-cn-common-vocab272727-pytorch)（[FunASR](https://github.com/modelscope/FunASR)） | 标点模型 | Apache-2.0 |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) | sherpa-onnx 使用的推理引擎 | MIT |

另外感谢 [Tatoeba](https://tatoeba.org/) 的例句，以及 AISHELL-1、Common Voice、WenetSpeech 和 ASCEND 的公开录音，它们用来测量输入和识别的准确率，不包含在本项目里。

词库的具体来源、版本和改动见 [data/dict/README.md](data/dict/README.md)。

## 许可证

程序使用 [GPL-3.0](LICENSE)。德语和英语词库使用 [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)。
