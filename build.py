# Writes index.html and en/index.html. Run it in the checkout of the gh-pages branch.
R='https://github.com/ccjake/multi_keyboard'
U='https://ccjake.github.io/multi_keyboard/'
def shot(b,n,w,h,alt): return f'''<div class="shot"><picture>
<source media="(prefers-reduced-motion: reduce)" srcset="{b}images/{n}.png">
<img src="{b}images/{n}.gif" width="{w}" height="{h}" loading="lazy" alt="{alt}">
</picture></div>'''
def li(x): return '\n'.join(f'<li>{i}</li>' for i in x)
def cols(x): return '\n'.join(f'<div><h3>{a}</h3><p>{b}</p></div>' for a,b in x)
def page(t):
    b=t['base']
    return f'''<!DOCTYPE html>
<html lang="{t['lang']}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>{t['title']}</title>
<meta name="description" content="{t['desc']}">
<meta property="og:type" content="website">
<meta property="og:title" content="{t['title']}">
<meta property="og:description" content="{t['desc']}">
<meta property="og:url" content="{U}{t['path']}">
<meta property="og:image" content="{U}images/icon.png">
<link rel="canonical" href="{U}{t['path']}">
<link rel="alternate" hreflang="zh-CN" href="{U}">
<link rel="alternate" hreflang="en" href="{U}en/">
<link rel="icon" type="image/png" href="{b}images/icon.png">
<link rel="stylesheet" href="{b}style.css">
</head>
<body>
<header class="band top"><div class="in">
<nav>
<a class="name" href="./"><img src="{b}images/icon.png" width="36" height="36" alt="">{t['name']}</a>
<a class="part" href="#features">{t['n_feat']}</a>
<a class="part" href="#install">{t['n_inst']}</a>
<a href="{R}">GitHub</a>
<a href="{t['other']}" lang="{t['olang']}" hreflang="{t['olang']}">{t['oname']}</a>
</nav>
<div class="hero">
<div>
<h1>{t['h1']}</h1>
<p class="lead">{t['lead']}</p>
<div class="buttons"><a class="button" href="{R}/releases/latest">{t['dl']}</a><a class="button second" href="#install">{t['how']}</a></div>
<p class="small">{t['req']}</p>
</div>
<img src="{b}images/keys.svg" width="640" height="560" alt="">
</div>
</div></header>
<main>
<section class="band" id="features"><div class="in two">
<div>
<p class="where">{t['both']}</p>
<h2>{t['mix_h']}</h2>
<p class="lead">{t['mix_p']}</p>
<dl class="types">
{chr(10).join(f'<div><dt>{a}</dt><dd lang="{l}">{c}</dd></div>' for a,c,l in [('backerei','Bäckerei','de'),('schon / schoen','schön','de'),('zm','怎么','zh-CN'),('nihoa','你好','zh-CN')])}
</dl>
<ul>
{li(t['mix_l'])}
</ul>
</div>
{shot(b,'mixed',480,557,t['mix_a'])}
</div></section>
<section class="band sync" id="sync"><div class="in">
<p class="where">{t['both']}</p>
<h2>{t['sync_h']}</h2>
<p class="lead">{t['sync_p']}</p>
{shot(b,'sync',980,570,t['sync_a'])}
<div class="cols">
{cols(t['sync_c'])}
</div>
</div></section>
<section class="band mod" id="modifier"><div class="in two flip">
<div>
<p class="where">{t['andr']}</p>
<h2>{t['mod_h']}</h2>
<p class="lead">{t['mod_p']}</p>
<ul class="keys">
{chr(10).join(f'<li><kbd>{k}</kbd><span>{v}</span></li>' for k,v in t['mod_k'])}
</ul>
<p>{t['mod_e']}</p>
</div>
{shot(b,'modifier',480,557,t['mod_a'])}
</div></section>
<section class="band voice" id="voice"><div class="in two">
<div>
<p class="where">{t['andr']}</p>
<h2>{t['voi_h']}</h2>
<p class="lead">{t['voi_p']}</p>
<ul>
{li(t['voi_l'])}
</ul>
</div>
{shot(b,'voice',480,557,t['voi_a'])}
</div></section>
<section class="band" id="install"><div class="in">
<h2>{t['ins_h']}</h2>
<p class="lead">{t['ins_p']}</p>
<div class="steps">
{chr(10).join(f'<div><h3>{h}</h3><ol>{chr(10)}{li(s)}{chr(10)}</ol>'+(f'<p class="note">{n}</p>' if n else '')+'</div>' for h,s,n in t['ins_s'])}
</div>
</div></section>
<section class="band more"><div class="in">
<h2>{t['more_h']}</h2>
<div class="cols">
{cols(t['more_c'])}
</div>
</div></section>
</main>
<footer class="band"><div class="in">
<h2>{t['th_h']}</h2>
<p>{t['th_1']}</p>
<p>{t['th_2']}</p>
<p>{t['lic']}</p>
<div class="links"><a href="{R}">{t['src']}</a><a href="{R}/blob/main/docs/ARCHITECTURE.md">{t['arch']}</a><a href="{R}/issues">{t['iss']}</a></div>
</div></footer>
</body>
</html>
'''
def a(n,u): return f'<a href="{u}">{n}</a>'
G='https://github.com/'
D=[a('rime-ice',G+'iDvel/rime-ice'),a('rime-pinyin-simp',G+'rime/rime-pinyin-simp'),a('libime',G+'fcitx/libime'),a('FrequencyWords',G+'hermitdave/FrequencyWords'),a('german-wordlist',G+'enz/german-wordlist'),a('SCOWL','http://wordlist.aspell.net/'),a('Hunspell',G+'wooorm/dictionaries')]
V=[a('X-ASR-zh-en','https://huggingface.co/GilgameshWind/X-ASR-zh-en'),a('sherpa-onnx',G+'k2-fsa/sherpa-onnx'),a('CT-Transformer','https://modelscope.cn/models/iic/punc_ct-transformer_zh-cn-common-vocab272727-pytorch'),a('FunASR',G+'modelscope/FunASR'),a('ONNX Runtime',G+'microsoft/onnxruntime')]
CC='https://creativecommons.org/licenses/by-sa/4.0/'
REL=R+'/releases/latest'
zh=dict(lang='zh-CN',base='',path='',title='多元输入法',name='多元输入法',other='en/',olang='en',oname='English',
desc='Windows 和安卓输入法：中文、德语、英语不切换就能混输，还有剪贴板同步、修饰键和离线语音输入。',
n_feat='功能',n_inst='安装',
h1='<span class="phrase">中文、德语、英语，</span><span class="phrase">不切换就能混输</span>',
lead='多元输入法（multi_keyboard）是 Windows 和安卓上的开源输入法。电脑和手机之间还能直接同步剪贴板。',
dl='下载最新版',how='怎么安装',req='Windows 64 位 · 安卓 8.0 起，64 位 · GPL-3.0 开源',
both='Windows 和安卓',andr='安卓',
mix_h='在中文键盘上直接打德语',mix_p='每次按键同时查询所有打开的语言，结果合并成一个候选列表。没有“当前语言”，也就不用切换。',
mix_l=['变音字母不用特意打，名词的大写自动补上。','候选跟着上下文走：光标前是德语时德语词靠前，是中文时中文靠前。','默认打开中文和德语，英语可以在设置的「候选语言」里勾选。'],
mix_a='连续输入 womenjintianqu、backerei、mai、brotchen，得到“我们今天去Bäckerei 买Brötchen”',
sync_h='电脑上复制，手机上粘贴',sync_p='反过来也一样。同一 Wi-Fi 下，设备组里的 Windows 和安卓设备互相同步复制的文字和图片。',
sync_a='在 Windows 上复制取件码，手机的候选栏里出现它，点一下粘贴；再在手机上复制网址，在 Windows 上粘贴',
sync_c=[('不经过服务器','只在局域网里直接传送，全程加密。标记为敏感的内容（例如密码管理器复制的）不会发送。'),('支持多台设备','新设备和组里任意一台核对一次 6 位数字，就能和全组同步，最多 33 台。'),('点一下就粘贴','收到的内容出现在手机的候选栏里，点 ▾ 还可以只挑其中几个字或词。'),('断线会补发','设备重新连上时，会收到最近一次复制的内容。图片最大 10 MB。')],
mod_h='按住 ⌘，键盘多出一层快捷操作',mod_p='不用再长按文字、拖动光标。',
mod_k=[('⌘','按住后手指滑出按键，光标跟着手指走，滑多远走多远'),('Q','再滑动，选中文字'),('A','全选'),('C','复制'),('V','粘贴，按住 ⌘ 可以连续粘贴')],
mod_e='每个字母的功能都可以在设置里改，还能设为剪切、撤销、重做或一个表情。',
mod_a='按住修饰键滑动来移动光标、选中文字，再复制、连续粘贴三次、全选',
voi_h='按住空格说话，没有网络也能用',voi_p='识别全部在手机上进行，录音不上传也不保存。演示是在飞行模式下录的。',
voi_l=['边说边出字，支持中文、英语和中英混说，暂不支持德语。','松手后用更准的模型再听一遍，优先选用你的自造词和学过的词。需要 6 GB 内存。','自动补上漏掉的逗号、句号和问号。','语音模型要先在设置的「语音输入」里联网下载一次，共 335 MB；内存不到 6 GB 的手机是 199 MB。之后不再需要网络。'],
voi_a='飞行模式下按住空格说话，文字边说边出现，松开后补上问号',
ins_h='安装',ins_p=f'安装包都在 <a href="{REL}">GitHub Releases</a> 里。',
ins_s=[('Windows',['运行 <code>setup.exe</code> 结尾的安装包，在 Windows 的提示里选“是”。','在“设置 &gt; 时间和语言 &gt; 语言和区域”里，打开中文或德语的“语言选项”，在“键盘”里添加“多元输入法”。'],'安装程序没有代码签名，Windows 可能提示“未知发布者”。目前不能在 32 位程序里使用。'),
('安卓',['安装 <code>.apk</code> 结尾的安装包。','打开应用，按提示启用并选择“多元输入法”。'],''),
('打开剪贴板同步',['在两台设备上都打开「剪贴板同步」：Windows 点候选栏右边的 ⚙，安卓在设置的「设备组」里。','在一台设备上选「允许加入」，在另一台上选中它并添加，核对两边的 6 位数字。'],'')],
more_h='还有这些',more_c=[('学习和自造词','选过的词会靠前，也可以把候选“放到首位”，或者给常用的文字设一个匹配码，例如 <code>dz1</code>。这些词会在设备组里同步。'),('隐私','输入内容不写日志。只有剪贴板同步、点击“检查更新”和下载语音模型时才使用网络。'),('外观','跟随系统的浅色和深色。安卓上可以调键盘高度、按键震动、数字行和 QWERTY / QWERTZ 布局。')],
th_h='致谢',th_1='词库和语言模型来自 '+'、'.join(D)+'。',th_2='语音输入使用 '+'、'.join(V)+f'。各项目的用途和许可证见 <a href="{R}#致谢">README</a>。',
lic=f'程序使用 <a href="{R}/blob/main/LICENSE">GPL-3.0</a>，德语和英语词库使用 <a href="{CC}">CC BY-SA 4.0</a>。',src='源代码',arch='架构说明',iss='反馈问题')
en=dict(lang='en',base='../',path='en/',title='multi_keyboard',name='multi_keyboard',other='../',olang='zh-CN',oname='中文',
desc='An input method for Windows and Android: type Chinese, German and English without switching, with clipboard sync, a modifier key and offline voice input.',
n_feat='Features',n_inst='Installation',
h1='Type Chinese, German and English without switching',
lead='multi_keyboard (多元输入法) is an open source input method for Windows and Android. It also syncs the clipboard between computer and phone. The app itself is in Chinese.',
dl='Download',how='How to install',req='Windows 64-bit · Android 8.0 or later, 64-bit · GPL-3.0',
both='Windows and Android',andr='Android',
mix_h='German, right on the Chinese keyboard',mix_p='Every key press looks in all the languages you have turned on and merges the results into one list of candidates. There is no “current language”, so there is nothing to switch.',
mix_l=['Umlauts need no special keys, and nouns get their capital letter.','Candidates follow the context: German words come first after German text, Chinese words after Chinese text.','Chinese and German are on at first. Turn on English under 候选语言 (candidate languages) in the settings.'],
mix_a='Typing womenjintianqu, backerei, mai and brotchen gives “我们今天去Bäckerei 买Brötchen”',
sync_h='Copy on the computer, paste on the phone',sync_p='And the other way round. Windows and Android devices in one group share the text and images you copy while they are on the same Wi-Fi.',
sync_a='A code copied on Windows appears in the candidate bar of the phone and is pasted with a tap; then a web address copied on the phone is pasted on Windows',
sync_c=[('No server','Everything goes directly over the local network and is encrypted. Content marked as sensitive, for example by a password manager, is not sent.'),('More than two devices','Compare a 6-digit number with any one device of the group, and the new device syncs with all of them. Up to 33 devices.'),('One tap to paste','What arrives is shown in the candidate bar of the phone. Tap ▾ to pick only some of its words.'),('Catches up','A device that reconnects gets what was copied last. Images can have up to 10 MB.')],
mod_h='Hold ⌘ for a layer of shortcuts',mod_p='No more long presses on text or dragging the cursor.',
mod_k=[('⌘','Hold it and slide off the key: the cursor follows your finger and moves as far as it does'),('Q','Then slide to select text'),('A','Select all'),('C','Copy'),('V','Paste; keep holding ⌘ to paste again')],
mod_e='You can change what each letter does in the settings, also to cut, undo, redo or an emoji.',
mod_a='Holding the modifier key and sliding moves the cursor and selects text, which is then copied, pasted three times and selected',
voi_h='Hold the space bar and speak, even offline',voi_p='Recognition runs entirely on the phone. Recordings are neither uploaded nor stored. This demo was recorded in airplane mode.',
voi_l=['Text appears while you speak, in Chinese, English or both mixed. German is not supported yet.','After you let go, a more accurate model listens again and prefers your own phrases and the words you use. Needs 6 GB of memory.','Missing commas, full stops and question marks are added.','Download the voice models once under 语音输入 (voice input) in the settings: 335 MB, or 199 MB on phones with less than 6 GB of memory. After that no network is needed.'],
voi_a='In airplane mode, text appears while speaking with the space bar held; a question mark is added after letting go',
ins_h='Installation',ins_p=f'Both packages are on <a href="{REL}">GitHub Releases</a>.',
ins_s=[('Windows',['Run the file ending in <code>setup.exe</code> and choose Yes when Windows asks.','In Settings &gt; Time &amp; language &gt; Language &amp; region, open the language options of Chinese or German and add 多元输入法 under Keyboards.'],'The setup is not code-signed, so Windows may warn about an unknown publisher. 32-bit programs are not supported yet.'),
('Android',['Install the file ending in <code>.apk</code>.','Open the app and follow the steps to enable and select 多元输入法.'],''),
('Turning on clipboard sync',['Turn on 剪贴板同步 (clipboard sync) on both devices: on Windows, click ⚙ at the right of the candidate bar; on Android it is under 设备组 (device group) in the settings.','Choose 允许加入 (allow joining) on one device, select it on the other one and add it. Check that both show the same 6 digits.'],'')],
more_h='Also included',more_c=[('Learned words and phrases','Words you have chosen move up, any candidate can be put first, and text you need often can get a code such as <code>dz1</code>. All of them sync within the device group.'),('Privacy','What you type is never logged. The network is used only for clipboard sync, when you check for updates, and to download the voice models.'),('Looks','Follows the light and dark theme of the system. On Android you can set the height of the keyboard, vibration, a number row, and QWERTY or QWERTZ.')],
th_h='Acknowledgements',th_1='Dictionaries and language model: '+', '.join(D)+'.',th_2='Voice input: '+', '.join(V)+f'. The <a href="{R}/blob/main/README.en.md#acknowledgements">README</a> lists what each one is used for and its license.',
lic=f'The program is licensed under <a href="{R}/blob/main/LICENSE">GPL-3.0</a>, the German and English dictionaries under <a href="{CC}">CC BY-SA 4.0</a>.',src='Source code',arch='Architecture (Chinese)',iss='Report a problem')
for t,p in ((zh,'index.html'),(en,'en/index.html')): open(p,'w',encoding='utf-8',newline='\n').write(page(t))
