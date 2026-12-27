# 物品图标（ItemIcons）的耗时与量法

给要改 `src/manage/ItemIcons` 的人看：`render()` / `load()` 在真素材上是多少、怎么量的、为什么是这个数。指标本身（"二十个物品、一百个模组 jar 的 `load()` 不超过 500 毫秒"）来自 #204 的合成表需求。

## 怎么量

一次性的出图 / 计时探针不进仓库：在构建目录里写一份小程序，按 `tests/CMakeFiles/verify_instances.dir/` 的编译与链接参数编出来（`includes_CXX.rsp`、`linkLibs.rsp`，外加 `tests/libwtfml_core_runtime.a`），源码里只调 `ItemIcons::render()` / `ItemIcons::load()`。计时读的就是 `wtfml_core_runtime.a` 里的产品实现。

```powershell
$env:PATH = "D:\Qt\Qt\6.10.1\mingw_64\bin;$env:PATH"
$env:QT_PLUGIN_PATH = 'D:\Qt\Qt\6.10.1\mingw_64\plugins'
$env:QT_QPA_PLATFORM = 'offscreen'
./probe_shots.exe --bench --runs 5 --size 64 --items <20 个 ID> --jars <本体 jar> <100 个模组 jar>
```

先热身一次再连量 5 次，`render()`（同步）与 `load()`（后台线程 + 回到主线程回调）各出一列，取中位。

## 数字

2026-12-27，本机 Intel Core Ultra 5 225H / 31.5 GB / Windows 11 家庭版 26200，MinGW 13.1、Qt 6.10.1，验证构建（`wtfml_core_runtime` 是 `-O0`）。

| 场景 | `load()` 5 次（ms） | 中位 |
| --- | --- | --- |
| 20 个 `minecraft:` 物品 + 本体 jar + 100 个模组 jar | 30 / 31 / 32 / 33 / 34 | 31 ms |
| 20 个 `refurbished_furniture:` 物品 + 本体 jar + 100 个模组 jar | 81 / 83 / 84 / 86 / 86 | 84 ms |
| 26.2 原版 27 个物品出总图（`render()`，含 37 MB 本体 jar） | 41 ms（1.20.1 的 22 MB 那份 25–27 ms） | — |

素材：本体 jar 是 `versions/26.2/26.2.jar`（37 MB、31709 个条目），模组 jar 取自两个已装实例的 `mods/` 目录（85 + 15 个）。

## 为什么是这个数

`render()` 里每个 jar 只打开一次，而且是**用到才打开**：打开 = 读中央目录（不解压任何条目）。

- 批量画 `minecraft:` 的物品，第一个 jar（本体）就命中，后面 100 个模组 jar 一次都不打开 —— 那 31 ms 基本全花在本体 jar 的中央目录和十几张贴图上。
- 画模组命名空间的物品才真的要沿着 jar 列表逐份看有没有 `assets/<ns>/items/…`，把 100 个模组 jar 的中央目录全读一遍；这 100 份加起来只多花约 50 ms。
- 物品所在的 jar 打开后，同一物品涉及的模型 JSON 与贴图都在这一份里重复命中内存里的条目表，不再碰盘。

限制：上面的计时在 `-O0` 的验证构建上量的，产品构建（`-O3`）只会更快；数字不含首次把 jar 读进系统文件缓存的那一趟。

## 出图核对（真素材，不入库）

总图在 `D:\AI\WTFML-develop\.tongxi\shots\item-icons\`（`.tongxi/` 不入库）：

| 文件 | 内容 | 结果 |
| --- | --- | --- |
| `item-icons-1.20.1.png` | 1.20.1 的 27 个物品，size=64 | 24 个画出来；缺 `chest`、`white_bed`、`shield` |
| `item-icons-26.2.png` | 26.2 的同 27 个物品 | 25 个画出来；缺 `chest`、`shield` |
| `item-icons-mod-refurbished_furniture.png` | 26.2 + `refurbished_furniture` 的 12 个物品 | 12 个全画出来 |

26.2 的白色床不是 `minecraft:special` 而是 `composite`（床头的 `block/white_bed_head` + 床尾，各自带 `transformation`）。按「非 model 类型取第一个 `minecraft:model`」的规则，画出来的是床头那一半，不是空图。
