# niri-snip

[English](README.md)

适用于 [Niri](https://github.com/YaLTeR/niri) 的 Snipaste 式截图和贴图工具。

按一下快捷键，屏幕就冻结。拖出选区后，用工具栏标注、保存、取消、贴图或复制。贴图是浮在屏幕上的图片：可以拖动，用滚轮缩放，双击或右键关闭。

![带工具栏的选区界面](docs/demo.png)
<sub>画面内容是测试程序生成的图片。</sub>

一个常驻的小程序 `niri-snipd`（C++ 和 Qt 6）提前备好工作，一个很小的 C 客户端 `niri-snip` 通过 Unix 套接字给它发命令，需要时顺便把它启动。所以浮层出现得很快。

## 性能

从按下快捷键到选区界面或贴图出现在屏幕上的时间：

| | 闲置 5 秒以上 | 连续使用 |
| --- | --- | --- |
| 截图选区（`niri-snip`） | 50–70 毫秒 | 通常 13–20 毫秒 |
| 贴图 | 10–23 毫秒 | 未测 |
| 最早的原型（每次按键启动 Python 脚本和 QML 窗口） | 490 毫秒 | 未测 |

测试环境：一块 3840x2160 屏幕，缩放 2.25，RTX 4070 SUPER，Niri 26.04。“出现在屏幕上”以合成器对第一帧的 frame 回调为准。闲置后的头几次截图可能更慢，最长测到 160 毫秒。

闲置后的时间花在哪里：按键传到常驻程序不到 1 毫秒；显卡降频时，把 4K 画面从显存复制出来要 39–47 毫秒；显示窗口要 9–24 毫秒。闲置时测不到 CPU 占用，内存约 160 MB，主要是留给下次截图用的整屏缓冲。

想测自己的机器，先停掉常驻程序，再在终端运行 `NIRI_SNIP_TIMING=1 niri-snipd`。

## 安装

Arch Linux 编译依赖：`gcc make pkgconf wayland qt6-base kguiaddons layer-shell-qt`。
运行时可选：`libnotify`（通知）、`satty` 或 `swappy`（标注按钮）。

```sh
make
sudo make install PREFIX=/usr/local      # niri-snip 和 niri-snipd 装到 $PREFIX/bin
```

`make uninstall` 卸载，`make clean` 删除 `build/`，支持 `DESTDIR`。KDE 头文件在别处时，设置 `KF6_INCLUDE`（默认 `/usr/include/KF6/KGuiAddons`）和 `LAYERSHELL_INCLUDE`（默认 `/usr/include`）。

在 `~/.config/niri/config.kdl` 里加入：

```kdl
spawn-at-startup "niri-snipd"

binds {
    F4 { spawn "niri-snip"; }
    F3 { spawn "niri-snip" "pin"; }
}
```

`spawn-at-startup` 这一行可以不写：客户端第一次使用时会自己启动守护进程，只是第一次按键会慢一些。

## 用法

| 命令 | 作用 |
| --- | --- |
| `niri-snip` | 冻结屏幕，选择区域 |
| `niri-snip pin` | 正在选择时：把选区贴出来。否则：把剪贴板里的图片贴出来 |
| `niri-snip pin FILE` | 贴一个图片文件 |
| `niri-snip unpin` | 关闭所有贴图 |
| `niri-snip cancel` | 关闭浮层 |

浮层里的操作：

| 输入 | 作用 |
| --- | --- |
| 拖动 | 选择区域；在选区内拖动是移动，拖边或角是调整大小 |
| 回车、Ctrl+C、在选区内双击 | 复制到剪贴板 |
| Ctrl+S | 保存为 PNG |
| 空格 | 用外部编辑器标注 |
| Ctrl+T，或 pin 命令 | 贴图 |
| Ctrl+A | 选中整个屏幕 |
| Esc、右键 | 右键先清除选区，再按一次关闭 |

贴图上：拖动移动，滚轮缩放（10% 到 800%），双击或右键关闭。图片以外的点击会交给下面的窗口。

## 设置

环境变量由 `niri-snipd` 读取，要设在守护进程启动的地方（例如 Niri 配置的 `environment` 块）。

| 变量 | 含义 |
| --- | --- |
| `NIRI_SNIP_DIR` | 保存图片的文件夹。默认是“图片”文件夹下的 `Screenshots` |
| `NIRI_SNIP_EDITOR` | 标注按钮运行的命令行，图片路径会加在末尾。默认依次找 `noctalia msg annotate`、`satty -f`、`swappy -f` |
| `NIRI_SNIP_THEME` | JSON 配色文件路径（无需重启守护进程即可热重载）。支持显式键名（`accent`、`handle_stroke`、`bar_bg`、`bar_border`、`bar_hover`、`bar_fg`、`bar_hover_fg`、`tag_bg`、`tag_fg`、`pin_border`）或 Material You / Matugen / 桌面外壳生成的配色（如 DMS、Noctalia）。不设置时使用内置配色 |
| `NIRI_SNIP_TIMING` | 设置后向 stderr 打印耗时 |

系统语言是中文时界面文字为中文，否则为英文。

## 工作方式

- 守护进程用 `wlr-screencopy` 把屏幕复制到一块保留复用的共享内存缓冲区。截屏开始前先映射浮层窗口，两件事同时进行。
- 窗口按真实设备像素绘制，在 2.25 这样的小数缩放下也不会被拉伸。
- 编码图片之前先隐藏浮层并刷新。自己的复制结果留在内存里，之后贴图不用解码。
- 贴图放在一个透明图层里，输入区域只覆盖图片本身。
- 图层 scope：`niri-snip` 和 `niri-snip-pins`。套接字：`$XDG_RUNTIME_DIR/niri-snipd-$WAYLAND_DISPLAY`。

## 测试

`make test` 会启动一个嵌套的 Niri 会话（不使用你的任何文件），在里面显示一张生成的图片，用虚拟指针、wtype 和 grim 比较像素来检查程序。需要 `niri mpv dbus wl-clipboard wtype grim python-pillow` 和一个正在运行的 Wayland 会话；不会碰你的桌面。测试窗口关闭之前要一直保持可见：窗口被挡住或移出屏幕后，合成器几乎不再给它刷新，按时间点击的用例会失败。

## 已知限制

- 多显示器和旋转的显示器在代码里做了处理，但没有在真实硬件上测试过。
- 只在 Niri 上测试过。其他支持 `wlr-screencopy` 和 `wlr-layer-shell` 的合成器可能也能用。
- 没有自动识别窗口：总是手动拖出区域。
- 贴图不接收键盘输入。

## 许可

MIT，见 [LICENSE](LICENSE)。`protocols/` 里的协议文件保留各自的许可文字。
