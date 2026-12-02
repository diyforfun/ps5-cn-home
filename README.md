# ps5-cn-home

项目地址：https://github.com/diyforfun/ps5-cn-home

日版锁区 PS5 一键切换系统语言（简体 / 繁体中文）并**快速、静默返回主页**的 ELF payload。

- `dist/ps5-chs-home.elf` — 简体中文（zh-Hans，语言 ID `11`）
- `dist/ps5-cht-home.elf` — 繁体中文（zh-Hant，语言 ID `10`）

发送一次即可：切换语言 → 自动回到 PS5 主页，成功路径不弹通知。手动发送时约 0.5～1.5 秒；放在 autoload（尤其第一项）时，语言切换会触发 ShellUI 重载，回主页会延后到重载完成后（最多约 5 秒）。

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

语言切换会让 ShellUI 重载，重载期间 URI 可能被吞掉或返回 0 却没导航。因此采用**长窗口幂等补发**：切换后每 400ms 重新读取前台用户、重新初始化并再发一次 URI，共 12 次（约 5 秒），哪一次落在重载完成之后就生效；手动发送时第一次即生效，后续重复无副作用。全部失败才回退到弱引用的 `sceSystemServiceNavigateToGoHome()`。这条 etaHEN / LightningMods 系的路径解决了早期直接调用 `sceSystemServiceNavigateToGoHome()` 在 payload 进程 context 下被 ShellUI 忽略的问题。

实现基于 [owendswang/ps5-syslang](https://github.com/owendswang/ps5-syslang) 的 ShellUI 注入与 Mono hook；返回主页机制参考 etaHEN / LightningMods 经 ps5-unified-autoloader、ps5-payload-manager 整理的实现。

## 构建产物校验

```
ps5-chs-home.elf
  SHA-256: 9d8440ea778ed14decf66acc3397dfa8b5fbff0f623805903c84e58ced792bc2
  大小:    191744 bytes

ps5-cht-home.elf
  SHA-256: c9f307604a71461d2319d7e1265939f41ac0315ad0ee0361a1185d05412eb85c
  大小:    191744 bytes

架构: ELF64 x86-64, PIE, dynamically linked
版本: v0.2（简繁双版本 / 长窗口幂等返主页 / 兼容 autoload / 静默）
```

## 使用

1. PS5 已越狱，并启动 `elfldr`（0.25 或更新版本，监听 9021 端口）或 Payload Manager。
2. 发送想要的 payload：
   - 简体：`ps5-chs-home.elf`
   - 繁体：`ps5-cht-home.elf`
3. 成功时没有提示：界面会自动回到 PS5 主页（手动约 0.5～1.5 秒；autoload 最多约 5 秒）。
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

返回主页时序可用编译参数调整：起始延时 `HOME_DELAY_US`（默认 500000，即 0.5 秒）、重试次数 `HOME_RETRIES`（默认 12）、重试间隔 `HOME_RETRY_INTERVAL_US`（默认 400000，即 0.4 秒）。例如想延长到约 8 秒窗口，在 Makefile 的 `BUILD_FLAGS` 行追加 `-DHOME_RETRIES=20` 再 `make`（或直接修改 `src/loader.c` 顶部的默认值）。总窗口约为 `HOME_DELAY_US + HOME_RETRIES × HOME_RETRY_INTERVAL_US`。

## 授权

GPL-3.0-or-later。上游代码版权归原作者所有；详见 `LICENSE` 与 `third_party/elfldr/NOTICE.md`。
