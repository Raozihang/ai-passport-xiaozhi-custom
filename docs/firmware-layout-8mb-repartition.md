# 8 MiB flash 重分区（录音/预留，兼容旧配置）

本分支把 **mini-program 版固件**（`partitions-miniapp.csv`，8 MiB）从
“全部空间占满、资源包只读”调整为“常驻数据区偏移不变、回收未用资源包空间”。
USB 版布局（`partitions.csv`）未改动。

## 新布局

| 分区 | 偏移 | 大小 | 说明 |
| --- | --- | --- | --- |
| nvs | 0x009000 | 24 KiB | **不变** |
| phy_init | 0x00F000 | 4 KiB | **不变** |
| factory | 0x010000 | 2.9375 MiB | **不变**（app 上限 0x2CE000） |
| recording | 0x2DE000 | 2 MiB | 新增 SPIFFS 录音存储（原 petart） |
| reserve | 0x4DE000 | 444 KiB | 新增预留（原 petart 尾 + companion 头） |
| imgava | 0x54D000 | 128 KiB | **不变** |
| assets | 0x56D000 | 192 KiB | 原 920 KiB，缩小（云端主题包上限随之为 192 KiB） |
| reserve2 | 0x59D000 | 744 KiB | 新增预留（原 assets 尾） |
| theme_cache | 0x653000 | 92 KiB | **不变** |
| cardid | 0x66A000 | 16 KiB | **不变** |
| imgframe | 0x66E000 | 152 KiB | **不变** |
| imgstore | 0x694000 | 32 KiB | **不变** |
| imguser | 0x69C000 | 32 KiB | **不变** |
| audio | 0x6A4000 | 80 KiB | **不变** |
| netcfg | 0x6BC000 | 16 KiB | **不变** |
| recovery | 0x6C0000 | 1.25 MiB | **偏移不变**（内容为更新后的常驻安装器） |
| 0x6B8000/0x6B9000 | — | 8 KiB | 安装 journal/备份表，未分配，**不变** |

精确算术：回收区 A `0x54D000-0x2DE000 = 0x26F000`（petart 0xDD000 + companion
0x192000），`2 MiB + 0x70000` 会多出 4 KiB，因此 reserve 实际为 **0x6F000
（444 KiB）**，以保证 imgava 0x54D000 不变。回收区 B `0x653000-0x56D000 =
0xE6000`：assets 0x30000 + reserve2 0xB6000 恰好填满。

`gen_esp32part.py --flash-size 8MB` 校验通过：无重叠，末尾正好 0x800000。

## 代码/打包适配

- `components/ui/presentation/src/companion_resources.c`、
  `components/platform/platform_esp32/src/platform_pet_art.c`：找不到
  petart/companion 时静默返回失败（不再清屏式打 ERROR/多行 WARN）；`app.c`
  启动只留一条 WARN，相关美术/资源功能禁用。旧 USB 布局行为不变。
- `components/ui/presentation/src/ui_profile.c`：主页占位图在 sprite 未映射时
  不再挂空图像（保留占位框与文案）。`app_plays.c`：无 petart 时 Dodge 入口
  保持菜单、功能禁用，不打开空白场景。
- 新增 `components/platform/platform_esp32/{include/platform,src}/recording_store.*`：
  `recording` SPIFFS 分区上的有界追加式录音存储（`recording_begin/write/
  finish/size/read/clear`、容量查询、串行写入；32 字节 `RCD1` magic+len+CRC
  头，断电后 `IN_PROGRESS` 残留可识别）。host 单测：`tests/host/
  test_recording_store.c`。
- `components/platform/xiaozhi/include/xz_theme.h`：mini-program 构建的
  `XZ_THEME_LIMIT` 随 assets 缩为 0x30000；更大的官方主题包会被拒绝而不是
  越界写。自定义 UI 不依赖主题包。
- `tools/pack_miniapp.py`：按分区表动态解析 flash 段（新布局只有
  bootloader/partition-table/app/imgava），不再要求 petart/companion/字库指纹。
- `installer/main/ota_download.c`：安装器可写分区列表缩为 factory+imgava，
  其余区段为 gap 不写；`recovery` 分区偏移不变。
- `.github/workflows/firmware-build.yml`：合并镜像改为 4 段并新增分区表校验。
- `tools/enable_self_update.py`：允许写入的段改为 factory/imgava/recovery。
- USB 发布链（`scripts/release.py`、`verify_release.py`、web_flasher）使用
  `partitions.csv`，本次未改，行为不变。

## 迁移步骤（必读）

新布局需要一次“分区表切换”刷写。**配置保留依赖“只刷必要段”**：

1. 备份/确认设备已有绑定、Wi-Fi。`nvs`(0x9000)、`cardid`(0x66A000)、
   `netcfg`(0x6BC000)、`audio`、`imgframe` 等偏移全部不变。
2. 已有设备（保留配置）用 USB 分段刷写本包以下段，**不要擦整片**：

   ```text
   0x000000  bootloader.bin
   0x008000  partition-table.bin
   0x010000  trae_card.bin
   0x54D000  imgava.bin
   0x6C0000  mobile-recovery.bin   # 更新后的常驻安装器（偏移不变）
   ```

   `-usb-first-install.zip` / `mobile-factory-partitions.zip` 的
   `FLASH-ADDRESSES.csv` 与 `enable-self-update.py` 可直接使用。刷完首启会
   自动格式化 `recording` SPIFFS；旧 petart/companion 数据落在新
   recording/reserve 区，不再读取。
3. 空白板卡：可用 `-usb-first-install.zip`（0x0 整包）或按
   `FLASH-ADDRESSES.csv` 刷全部段。
4. **不要把 `FoloToy-AI-Passport-full.bin` 从 0x0 直接刷到已有设备**：
   merge 镜像在 0x9000..0xF000 等 gap 处是 0xFF，从 0x0 写入会擦掉 NVS
   （配置丢失）。整包仅用于空白板或允许清空的卡。“全量刷写”= 上面第 2 步
   的分段全量，而不是 0x0 的 merge 镜像。
5. 主题：assets 从 920 KiB 缩到 192 KiB，大于 192 KiB 的旧/云端主题包会被
   拒绝（界面继续用内置表情），这属于已知降级；自定义 UI 不依赖主题包。

## 回滚（旧布局）

旧 mini-program 布局仍在 git 历史（`8f839c0` 的 `partitions-miniapp.csv`）：

| 分区 | 偏移 | 大小 |
| --- | --- | --- |
| petart | 0x2DE000 | 0xDD000 |
| companion | 0x3BB000 | 0x192000 |
| imgava | 0x54D000 | 0x20000 |
| assets | 0x56D000 | 0xE6000 |
| theme_cache | 0x653000 | 0x17000 |
| cardid / imgframe / imgstore / imguser / audio | 0x66A000 起 | 不变 |
| netcfg | 0x6BC000 | 0x4000 |
| recovery | 0x6C0000 | 0x140000 |

回滚时按旧包的 `flash_args` 分段刷入（同样保留 nvs/netcfg/cardid 偏移），
`recording` 分区内的录音数据在新布局下不可读、回滚后同样不再可用；旧主题
assets 需重新安装，否则主题流程会视为无主题。

## 未验证项/风险

- 无实机：启动日志、录音 SPIFFS 格式化、主题包 192 KiB 上限、Dodge 禁用
  路径只在 host 测试/构建层面验证。
- 录音功能只提供存储层与单测，尚未接入录音业务/UI。
- 恢复安装器需按本分支 `installer/` 重新构建镜像后随包刷入；本提交没有
  重新生成/分发 `AI-Passport-Recovery.bin`。
- 旧设备通过**旧**常驻安装器做 BLE/Wi-Fi 在线更新无法跨过布局切换：必须
  先 USB 刷入新安装器与分区表（第 2 步）。
