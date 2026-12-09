# 真空夹具膜接触求解库与计算服务

真空夹具试压前，工装师需要知道方膜被向下压差压下后，各限位墩承受的反力。
本仓库提供一套**零第三方依赖的 C++17 求解库**、一个 **HTTP/JSON 接触计算服务**、
命令行工具、独立精度验证套件、试算数据，以及可直接 `docker compose up` 启动的
容器化服务。

库内包含两个求解器：

1. **固定墩高接触求解器**（`POST /solve`）：刚性限位墩的单侧接触互补问题；
2. **压溃垫试算求解器**（`POST /api/v1/crush-trial`）：带屈服力的可压碎
   垫片、1～32 级保压、不可逆永久压缩累计，每级返回各墩反力与各垫累计
   永久压缩量（反力误差 ≤ 0.01 N、压缩量误差 ≤ 0.01 mm）。

模型与工装的五点小挠度膜模型严格一致：

- 方膜边长 `L = 1 m`，均匀张力 `T = 1000 N/m`，四边下挠为零；
- 网格为 **127×127 个等距内点**，间距 `h = L/(127+1) = 1/128 m`，
  内点坐标 `x_i = i·h, y_j = j·h`（`i,j = 1..127`）；
- 向下压差 `p ∈ [0, 1000] Pa`（向下为正，下挠 `w` 向下为正，单位 m）；
- 每个限位墩位于一个内点，容许下挠 `δ_k ∈ [0, 0.08] m`；墩只提供向上反力
  `R_k ≥ 0`，满足单侧接触互补条件：

```
K w = f_p - C R,   K = T·L5,  (L5 w)_ij = 4w_ij - w_{i-1,j} - w_{i+1,j}
                                                  - w_{i,j-1} - w_{i,j+1}
f_p = p·h² （每个内点的压力合力，N）
w_{q_k} ≤ δ_k ;  R_k ≥ 0 ;  R_k·(δ_k - w_{q_k}) = 0
```

即“膜不得穿过限位墩；墩只能向上施力；脱离时反力为零”。该问题是严格凸的
二次规划（最多 4 个不等式），求解器用**矩阵-free 共轭梯度**解线性系统、
对至多 `2^4=16` 个主动集枚举取唯一 KKT 可行解。

## 验收指标与实测结果

| 要求 | 指标 | 本实现实测（对照精确离散谱参考解） |
|---|---|---|
| 全膜最大下挠误差 | ≤ 1e-5 m | **~7e-15 m**（127×127 全场逐点） |
| 各墩反力误差 | ≤ 0.01 N | **~3e-12 N** |
| 求解进程峰值 RSS | ≤ 24 MiB | 动态 CLI ~4.8 MiB；静态服务/CLI ~2.7 MiB |
| 网格/模型一致性 | 127×127 内点、五点 | 与离散矩阵的正弦模对角化参考解机器精度一致 |
| 试算数据 | 只调高一墩使另一墩卸载 | `data/trial_raise_unload.json`，见下 |
| 压溃垫反力误差 | ≤ 0.01 N | 与独立谱箱约束参考解一致，**< 1e-7 N** |
| 压溃垫永久压缩误差 | ≤ 0.01 mm | 与独立谱箱约束参考解一致，**< 1e-6 mm**；验收工况 A 垫 7.0788 mm |
| C++ 库可直接链接 | 静态库 + 头文件 + C ABI + CMake/pkg-config | `examples/tooling_link.cpp` 编译运行通过（含压溃垫试算） |
| 服务可 Compose 启动 | `docker compose up` | `Dockerfile`（多阶段、全静态）+ `docker-compose.yml`（24m cgroup 上限） |

一键复现全部检查：

```bash
scripts/verify.sh        # 构建 + 302 项检查 + 精度表 + 链接示例 + RSS + HTTP 冒烟 + 静态构建
```

## 快速开始

### 方式一：本机直接构建（仅需 g++/make，无任何外部库）

```bash
make all                 # 库(静态+共享)、服务、CLI、测试、链接示例
make test                # 运行数值/接触/ABI/试算套件（打印精度对照表）
scripts/check_rss.sh     # 校验求解进程峰值 RSS < 24 MiB
scripts/api_smoke.sh     # 启动服务并跑 HTTP 契约冒烟
```

命令行求解（请求/响应与 HTTP API 完全相同的 JSON schema）：

```bash
./build/membrane-cli solve data/sample_request.json
echo '{"pressure_pa":1000,"posts":[{"id":"C","x_m":0.5,"y_m":0.5,
      "allowable_deflection_m":0.02}]}' | ./build/membrane-cli
./build/membrane-cli trial data/trial_raise_unload.json   # 运行“调高A使B卸载”试算
./build/membrane-cli crush data/trial_crush_shims.json    # 运行压溃垫试算（带机器检查）
./build/membrane-cli --healthcheck http://127.0.0.1:8080/healthz
```

### 方式二：Docker Compose 启动接触计算服务

```bash
docker compose up --build          # 监听宿主机 8080 与 8000
curl -s http://127.0.0.1:8080/healthz
curl -s -X POST http://127.0.0.1:8080/solve \
  -H 'Content-Type: application/json' \
  -d @data/sample_request.json | head -c 400
curl -s http://127.0.0.1:8080/api/v1/trial/raise-unload | python3 -m json.tool
curl -s http://127.0.0.1:8080/api/v1/trial/crush-shims | python3 -m json.tool
```

镜像为多阶段构建：构建期 `g++/make`，运行期 `FROM scratch` + 全静态二进制
（约 2.5 MB），并内置 `--healthcheck` 探针；Compose 以 `mem_limit: 24m`
落实工控机内存预留。

> 本开发环境未安装 Docker，因此容器镜像未在此处实际构建；但 Dockerfile 所依赖的
> 静态构建已用同一工具链在本机验证（`make static`，静态服务可启动、可健康检查、
> 求解正确，峰值 RSS 2740 KiB）。

## HTTP API（摘要）

`POST /solve`（别名 `/api/v1/solve`、`/api/solve`、`/calculate` 等）：

```json
{
  "pressure_pa": 1000.0,
  "tension_n_per_m": 1000.0,
  "grid_n": 127,
  "include_field": true,
  "posts": [
    {"id": "center", "x_m": 0.5, "y_m": 0.5, "allowable_deflection_m": 0.020},
    {"id": "P2", "i": 32, "j": 96, "allowable_deflection_m": 0.045}
  ]
}
```

坐标三种写法均可：`x_m/y_m`（米，自动吸附到最近内点）、`i/j`（1-based 内点序号）、
或在 `x/y` 槽位传 1..127 的整数（按内点序号解释）。响应包含：

- `deflection_field_m`：127×127 数组，`field[i0][j0] = w((i0+1)h,(j0+1)h)`，
  向下为正（米）；另附 `x_nodes_m`/`y_nodes_m` 坐标轴；
- `max_deflection_m` 与 `max_deflection_location`（含网格序号与物理坐标）；
- `posts[]`：每墩的 `deflection_m`、`reaction_n`（脱离时为 `0`）、`contact`；
  以及顶层 `reactions_n`（`{id: N}`）、`contact_post_ids`、`detached_post_ids`；
- `equilibrium_n`：压力合力、墩反力之和、四边张力反力（离散全局平衡）；
- `solver_diagnostics`：CG 迭代/残差、`peak_rss_kb` 等。

完整字段、错误码与示例见 **[`docs/API.md`](docs/API.md)**。
其他路由：`GET /healthz`、`GET /api/v1/info`、
`GET /api/v1/trial/raise-unload`（直接运行内置试算并返回两工况报告）、
`POST /api/v1/crush-trial`（压溃垫试算）、
`GET /api/v1/trial/crush-shims`（内置压溃垫试算数据集）、
`GET /`（中文使用说明页）。

## 试算数据：只调高 A 墩，使 B 墩卸载

数据集：[`data/trial_raise_unload.json`](data/trial_raise_unload.json)
（含两个仅差 A 墩容许下挠量的工况与机器可判定的检查项）。

几何与参数（`p = 1000 Pa`，T=1000 N/m）：

| 墩 | 网格 (i,j) | 物理坐标 (m) | δ 调高前 | δ 调高后 |
|---|---|---|---|---|
| A（膜中心） | (64,64) | (0.500000, 0.500000) | 0.050 m | **0.010 m**（墩顶抬高 40 mm） |
| B（相邻墩） | (67,64) | (0.523438, 0.500000) | 0.055 m | 0.055 m（不变） |

计算结果（本仓库求解器 + 谱参考解一致）：

| 工况 | A 反力 (N) | B 反力 (N) | B 点下挠 (m) | 全膜最大下挠 (m) |
|---|---|---|---|---|
| 调高前（两墩均接触） | 20.6983 | 8.7649 | 0.055000（=δ_B） | 0.063551 |
| 调高 A 后 | **68.3642** | **0（脱离）** | 0.039278 < 0.055（裕量 15.7 mm） | 0.054206 |

机理：A 墩调高后约束更硬，A 反力由 20.7 N 增至 68.4 N；其向上作用力经
膜张力耦合使 B 点下挠降到限位以下，B 墩脱离、反力归零。运行
`./build/membrane-cli trial data/trial_raise_unload.json` 或访问
`GET /api/v1/trial/raise-unload` 可复现，检查项全部通过（退出码 0）。

## 压溃垫试算：多级保压下的反力与永久压缩

垫片装在限位墩与膜之间，只受压；反力未达**屈服力**前垫片不压短，达到后在
恒定屈服力下塑性压短，**卸载不回弹**，膜离开垫顶时该墩反力归零。试算每次
都从全新垫片开始，按 1～32 级压差（每级 0～1000 Pa）依次保压，返回每级
平衡时各墩反力与各垫片的累计永久压缩量。

数据集：[`data/trial_crush_shims.json`](data/trial_crush_shims.json)，
沿用双墩样例**调高前**的布置：

| 墩 | 网格 (i,j) | 新垫初始间隙 | 屈服力 |
|---|---|---|---|
| A（膜中心） | (64,64) | 0.050 m | **10 N** |
| B（相邻墩） | (67,64) | 0.055 m | **30 N** |

按 `800、1000、800、0 Pa` 试压的实测结果：

| 级别 | 压差 (Pa) | A 反力 (N) / 状态 | B 反力 (N) / 状态 | A 累计压短 (mm) |
|---|---|---|---|---|
| 1 | 800 | 9.5933 / 刚性（仅 A 承力） | 0 / 脱离 | 0.0000 |
| 2 | 1000 | **10.0000 / 屈服压短** | 14.5222 / 刚性 | 7.0788 |
| 3 | 800 | 0 / **脱离（仅 B 承力）** | 4.1078 / 刚性 | 7.0788 |
| 4 | 0（全卸压） | 0 / 脱离 | 0 / 脱离 | **7.0788（不回弹）** |

即两次 800 Pa 保压承力墩分别只有 A 和 B；完全卸压后 A 垫仍压短
**7.0788 mm（约 7.079 mm）**，B 垫从未压短。复现方式：

```bash
./build/membrane-cli crush data/trial_crush_shims.json     # 数据集 + 机器检查
curl -s http://127.0.0.1:8080/api/v1/trial/crush-shims | python3 -m json.tool
curl -s -X POST http://127.0.0.1:8080/api/v1/crush-trial \
  -H 'Content-Type: application/json' -d '{
    "pressure_levels_pa": [800, 1000, 800, 0],
    "shims": [
      {"id": "A", "i": 64, "j": 64, "initial_gap_m": 0.050, "yield_force_n": 10},
      {"id": "B", "i": 67, "j": 64, "initial_gap_m": 0.055, "yield_force_n": 30}
    ]}'
```

数学上每级是严格凸的箱约束二次规划
`min ½ RᵀGR − dᵀR, 0 ≤ R_k ≤ F_k`（`G` 为墩间影响矩阵），枚举 `3^m`
（m ≤ 4，至多 81）种“脱离/刚性/屈服”状态取唯一 KKT 解；测试套件用
独立的谱影响矩阵实现同一箱约束枚举作为参考解。

## 精度如何保证

`tests/test_main.cpp` 内置一个**独立的精确离散参考解**：对五点矩阵做
离散正弦模对角化（127×127 个模态完整求和），并用谱影响矩阵独立枚举主动集。
它与生产代码的 CG 路径、JSON 层、C ABI 互不共享线性代数实现。套件覆盖：

- 无接触均匀载荷：全场与精确离散解逐点比较；
- 单墩 / 试算两工况 / 四墩混合（含 δ=0、脱离墩）/ 近角墩；
- `p=0` 零载荷；坐标写法等价性；输入校验（压力/δ 越界、重复墩、超 4 墩）；
- JSON facade 与 C ABI（含 `membrane_solve_json`）；
- 压溃垫试算：独立谱影响矩阵 + 独立 `3^m` 箱约束枚举参考解，覆盖单垫、
  双垫验收序列、四垫混合、卸载后再加载、永久压缩不可逆与全部输入校验；
- 压溃垫 JSON facade、C ABI（`membrane_solve_crush` /
  `membrane_solve_crush_json`）与内置数据集；
- 内置试算数据集与 RSS 上限。

最近一次运行：**302 项检查全部通过**，接触求解最大场误差 ~7.4e-15 m、
最大反力误差 ~3.1e-12 N；压溃垫反力与永久压缩相对独立谱参考解误差
< 1e-7 N / < 1e-6 mm，远优于 0.01 N / 0.01 mm 的验收阈值。

## 工装程序直接链接 C++ 求解库

- 头文件：[`include/membrane/contact_solver.hpp`](include/membrane/contact_solver.hpp)
  （固定墩接触 C++ API）、
  [`include/membrane/crush_solver.hpp`](include/membrane/crush_solver.hpp)
  （压溃垫试算 C++ API）、
  [`include/membrane/membrane_c.h`](include/membrane/membrane_c.h)（稳定 C ABI）、
  [`include/membrane/json_api.hpp`](include/membrane/json_api.hpp)（JSON 门面）。
- 静态库：`build/libmembrane_contact.a`（`make lib`）；共享库：
  `build/libmembrane_contact.so`（`make shared`）。
- 链接示例：[`examples/tooling_link.cpp`](examples/tooling_link.cpp)
  （`make example`，含压溃垫试算）；Python/FFI 示例：
  [`examples/ctypes_client.py`](examples/ctypes_client.py)
  （`make ctypes`，仅用标准库 ctypes，含 `membrane_solve_crush_json`）。
- CMake 集成：[`CMakeLists.txt`](CMakeLists.txt) 提供 `membrane_contact`
  目标、安装规则、`MembraneContactConfig.cmake` 与 pkg-config
  （`cmake -S . -B build && cmake --build build`）。

最小链接命令：

```bash
g++ -std=c++17 -O2 -Iinclude examples/tooling_link.cpp \
    build/libmembrane_contact.a -o tooling-link-example
```

C 程序可用 `membrane_solve()`（结构体数组入参、返回场与反力）或
`membrane_solve_json()`（JSON 字符串进/出，与 HTTP 同 schema）；压溃垫
试算对应 `membrane_solve_crush()`（级别×垫片二维结果表，
`membrane_free_crush_result()` 释放）与 `membrane_solve_crush_json()`。

## 仓库结构

```
include/membrane/     公共头：接触/压溃垫 C++ API、JSON 门面、C ABI
src/                  求解核心(CG+主动集/3^m 箱约束)、JSON 解析/序列化、
                      C 包装、极简 HTTP/1.1 服务器、服务与 CLI 入口、试算运行器
tests/                独立谱参考解 + 302 项检查；Python 标准库 HTTP 冒烟 / pytest 契约
examples/             C++ 直接链接示例；Python ctypes 示例
data/                 试算数据集 trial_raise_unload.json /
                      trial_crush_shims.json；示例请求
scripts/              verify.sh / check_rss.sh / api_smoke.sh
cmake/                CMake 包配置模板
Dockerfile            多阶段、全静态 scratch 镜像
docker-compose.yml     服务编排 + 24 MiB cgroup 上限 + 健康检查
```

## 运行环境

- 构建：g++ ≥ 10（开发机为 g++ 12.2，Debian 12）、GNU make；无需
  CMake、无需第三方库（CMake 仅为下游集成提供）。
- 服务/CLI 运行：Linux（POSIX socket、`getrusage`）；静态二进制可在
  无 libc 的 scratch/工控机上运行。
- 容器：Docker + Docker Compose v2。
