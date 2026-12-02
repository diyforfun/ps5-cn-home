# ps5-cn-home

项目地址：https://github.com/diyforfun/ps5-cn-home

日版锁区 PS5 一键切换系统语言（简体 / 繁体中文）并**快速、静默返回主页**的 ELF payload。

- `dist/ps5-chs-home.elf` — 简体中文（zh-Hans，语言 ID `11`）
- `dist/ps5-cht-home.elf` — 繁体中文（zh-Hant，语言 ID `10`）

发送一次即可：切换语言 → 约 0.5～1.5 秒后自动回到 PS5 主页，成功路径不弹通知。

## 原理

日版锁区机器的“主机语言”菜单里看不到中文。社区发现的触发路径是：

> 设置 → 配件 → 其他配件 → 键盘类型改为“简体中文”/“繁体中文” → 返回 系统 → 语言 → 主机语言中出现对应中文。

本插件不模拟手柄点菜单（UI 动画和焦点漂移容易失败），而是直接在 `SceShellUI` 进程内调用该路径最终触发的同一个内部方法：

```
LanguageModule.ChangeSystemLanguage(11, Promise)   // 简体中文
LanguageModule.ChangeSystemLanguage(10, Promise)   // 繁体中文
```

切换后采用与 PS 键等效的 ShellUIUtil URI 返回主页：

```
加载 /system_ex/common_ex/lib/libSceShellUIUtil.sprx
sceShellUIUtilInitialize()
sceShellUIUtilLaunchByUri("pshomeui:navigateToHome?bootCondition=psButton", {size, userId})
```

若 ShellUI 正处于重载导致首次 URI 被忽略，会每 250ms 重试，最多 3 次；全部失败才回退到弱引用的 `sceSystemServiceNavigateToGoHome()`。v1 中直接调用后者在 payload 进程 context 下会被 ShellUI 忽略，因此改用这条 etaHEN / LightningMods 系的路径。

实现基于 [owendswang/ps5-syslang](https://github.com/owendswang/ps5-syslang) 的 ShellUI 注入与 Mono hook；返回主页机制参考 etaHEN / LightningMods 经 ps5-unified-autoloader、ps5-payload-manager 整理的实现。

## 构建产物校验

```
ps5-chs-home.elf
  SHA-256: 556c5a79b337a20eacca07ac04f73c11f19f8ac6764f7f41a517367d82bbbb44
  大小:    191744 bytes

ps5-cht-home.elf
  SHA-256: 266b355a74bf86e8636a57146f9e4df1c411909ada7f5c4415bb7ba01cc05dcd
  大小:    191744 bytes

架构: ELF64 x86-64, PIE, dynamically linked
版本: v1.2（简繁双版本 / URI 返主页 / 0.5s / 静默）
```

## 使用

1. PS5 已越狱，并启动 `elfldr`（0.25 或更新版本，监听 9021 端口）或 Payload Manager。
2. 发送想要的 payload：
   - 简体：`ps5-chs-home.elf`
   - 繁体：`ps5-cht-home.elf`
3. 成功时没有提示：约 0.5～1.5 秒后界面自动回到 PS5 主页。
   - `PS5 SysLang: 已经是简体中文 / 已經是繁體中文` → 同样会返回主页。
   - 其他提示（如 `SceShellUI not found`、`hook failed`、`切换完成，请按 PS 键返回主页`）→ 出现问题，请查看屏幕提示。
4. 切换过程中可能出现短暂黑屏或 ShellUI 报错，上游工具说明“最终仍会成功”，请勿立即断电或重复连发。

## 重要限制

- **日版锁区机器重启后会恢复日文**。这是区域锁策略决定的，不是插件失效；每次越狱/重启后需要重新发送一次。可加到 Payload Manager 的自动加载列表，但**必须放在最后一项**，并留足延时（建议前面加 `!3000` 以上）。
- 上游 syslang 报告已在 4.03、12.20、13.60 固件测试；返回主页 URI 在 12.40 的 PS5 Slim 上有实测。其他固件未验证。
- 该方案改的是 ShellUI 界面语言。少数游戏按机器区域/语言独立判定，可能仍显示对应区域语言。
- 折腾有风险，可能导致 ShellUI 崩溃或需要重启；请不要短时间反复注入，操作前自行做好备份。

## 本地重新构建

依赖：`ps5-payload-dev/sdk` v0.43 二进制发行版、LLVM 18（提供 `llvm-config` / `clang` / `lld`）。

```bash
export LLVM_CONFIG=/opt/homebrew/opt/llvm@18/bin/llvm-config
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk   # v0.43
make
# 输出：dist/ps5-chs-home.elf 与 dist/ps5-cht-home.elf
```

Makefile 固定 `LANGUAGES ?= zh-Hans:11 zh-Hant:10`，链接了 `-lSceUserService`，并去掉了 SDK wrapper 在 LLVM 18 下会误报的 `-nostartfiles` 参数。

返回主页时序可用编译参数调整，例如更保守的 1 秒起步、5 次重试：在 Makefile 的 `BUILD_FLAGS` 行追加 `-DHOME_DELAY_US=1000000 -DHOME_RETRIES=5` 再 `make`（或直接修改 `src/loader.c` 顶部的默认值）。

## 授权

GPL-3.0-or-later。上游代码版权归原作者所有；详见 `LICENSE` 与 `third_party/elfldr/NOTICE.md`。
