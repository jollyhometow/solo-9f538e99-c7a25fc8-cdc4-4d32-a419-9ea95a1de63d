# 接触计算服务 API 参考

- 基础路径：`http://<host>:8080`（同时监听 `8000`；端口可用
  `--port`/`--ports` 或环境变量 `MEMBRANE_PORT`/`MEMBRANE_PORTS`/`PORT` 配置）
- 内容类型：请求/响应均为 `application/json; charset=utf-8`
- 所有计算在进程内完成，无外部依赖；单次典型耗时数十毫秒（127×127，≤4 墩）。

## 1. `POST /solve`（主求解）

别名：`POST /api/v1/solve`、`POST /api/solve`、`POST /api/v1/contact`、
`POST /contact`、`POST /calculate`、`POST /api/calculate`。

### 请求体

| 字段 | 类型 | 必填 | 取值/默认 | 说明 |
|---|---|---|---|---|
| `pressure_pa` | number | 是 | `[0, 1000]` | 向下压差（Pa）。别名 `pressure_difference_pa`/`pressure`/`dp_pa`/`dp`/`p` |
| `tension_n_per_m` | number | 否 | `1000`，>0 | 膜均匀张力（N/m）。别名 `tension`/`T` |
| `grid_n` | integer | 否 | `127` | 每边**内点**数；模型固定按 127 验收。别名 `grid_points`/`grid_size`/`grid`/`n_interior` |
| `side_m` | number | 否 | `1.0` | 方膜边长（m） |
| `include_field` | bool | 否 | `true` | 是否返回 127×127 全场下挠。别名 `return_field`/`field` |
| `posts` | array | 是 | 1..4 项 | 限位墩；位置互异。别名 `limit_posts`/`stops`/`piers`/`supports` |

`posts[]` 每项：

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `id` | string | 否 | 墩标识；缺省为 `P1..P4`。别名 `name`/`label` |
| `allowable_deflection_m` | number | 是 | 容许下挠 δ（m），`[0, 0.08]`。别名 `allowable_deflection`/`allowable`/`delta_m`/`delta`/`max_deflection_m`/`deflection_limit_m` |
| `i`,`j` | integer | 二选一 | 1-based 内点序号，`1..grid_n`；`i` 沿 x、`j` 沿 y。别名 `ix/iy`、`x_index/y_index`、`grid_i/grid_j`、`row/col` |
| `x_m`,`y_m` | number | 二选一 | 物理坐标（m），`[0, side]`，自动 `round(x/h)` 吸附到最近内点。别名 `x/y`、`x_coord_m/y_coord_m`。若 `x/y` 为 `> side` 的整数（如 `64`），按 1-based 内点序号解释 |

坐标解析后会在响应中回显为 `posts[].i/j/x_m/y_m`，便于核对。

### 请求示例

```bash
curl -s -X POST http://127.0.0.1:8080/solve \
  -H 'Content-Type: application/json' \
  -d '{
    "pressure_pa": 1000,
    "posts": [
      {"id": "A", "x_m": 0.5, "y_m": 0.5, "allowable_deflection_m": 0.05},
      {"id": "B", "i": 67, "j": 64, "allowable_deflection_m": 0.055}
    ]
  }'
```

### 成功响应（HTTP 200，节选）

```json
{
  "ok": true,
  "model": "five-point-small-deflection-membrane",
  "version": "membrane-contact-solver 1.0.0",
  "pressure_pa": 1000.0,
  "tension_n_per_m": 1000.0,
  "grid": {"n_interior": 127, "spacing_m": 0.0078125,
           "side_m": 1.0, "boundary_deflection_m": 0.0},
  "max_deflection_m": 0.0635505121787,
  "max_deflection": 0.0635505121787,
  "max_deflection_location": {"i": 64, "j": 64, "x_m": 0.5, "y_m": 0.5,
                              "value_m": 0.0635505121787},
  "x_nodes_m": [0.0078125, 0.015625, "...", 0.9921875],
  "y_nodes_m": [0.0078125, 0.015625, "...", 0.9921875],
  "deflection_field_m": [[0.0, "... 127 entries ..."], "... 127 rows ..."],
  "field_ordering": "deflection_field_m[i0][j0] = w((i0+1)*h, (j0+1)*h), downward positive, metres",
  "posts": [
    {"id": "A", "i": 64, "j": 64, "x_m": 0.5, "y_m": 0.5,
     "allowable_deflection_m": 0.05, "deflection_m": 0.05,
     "reaction_n": 20.698307..., "contact": true, "status": "contact"},
    {"id": "B", "i": 67, "j": 64, "x_m": 0.5234375, "y_m": 0.5,
     "allowable_deflection_m": 0.055, "deflection_m": 0.055,
     "reaction_n": 8.764864..., "contact": true, "status": "contact"}
  ],
  "reactions_n": {"A": 20.698307..., "B": 8.764864...},
  "reactions":  {"A": 20.698307..., "B": 8.764864...},
  "contact_post_ids": ["A", "B"],
  "detached_post_ids": [],
  "equilibrium_n": {"pressure_resultant_n": 984.436035156,
                    "sum_post_reactions_n": 29.463...,
                    "boundary_edge_reactions_n": 954.97...},
  "solver_diagnostics": {
    "method": "matrix-free CG + exhaustive active-set enumeration",
    "cg_tolerance": 1e-14, "cg_solves": 4,
    "cg_iterations_total": 1115,
    "cg_max_relative_residual": 9.98e-15,
    "peak_rss_kb": 4860, "rss_limit_mib": 24.0
  }
}
```

说明：

- `deflection_field_m` 为 127×127 行优先数组，单位 m，向下为正；边界四边
  `w=0` 不在数组内（坐标轴见 `x_nodes_m/y_nodes_m`）。
- 接触墩的 `deflection_m` 回显为精确的容许值 δ（约束值）；脱离墩的
  `reaction_n` 恒为 `0`、`contact=false`，其 `deflection_m` 为自由场实际值
  且严格小于 δ。
- `equilibrium_n` 满足离散平衡：`pressure_resultant_n = Σ p·h²·n²`，
  且等于 `sum_post_reactions_n + boundary_edge_reactions_n`。
- `peak_rss_kb` 为服务/CLI 进程 `getrusage(RUSAGE_SELF).ru_maxrss`
  （Linux 单位 KiB，峰值高水位）。

### 错误响应（HTTP 400/500）

```json
{"ok": false, "error": {"code": "INVALID_REQUEST", "
                         "message": "pressure_pa must be within [0, 1000] Pa"}}
```

| HTTP | `code` | 触发条件 |
|---|---|---|
| 400 | `INVALID_JSON` | 请求体不是合法 JSON |
| 400 | `INVALID_REQUEST` | 顶层不是对象；`posts` 缺失/非数组/数量不在 1..4；墩位置重合；坐标越界；网格参数非法 |
| 400 | `MISSING_FIELD` | 缺 `pressure_pa` 或某墩缺 `allowable_deflection_m` |
| 400 | `SOLVER_INPUT_REJECTED` | 压力/δ/张力等数值越界或非有限 |
| 404 | `NOT_FOUND` | 未知路由 |
| 413 | `PAYLOAD_TOO_LARGE` | 请求体超过 2 MiB |
| 500 | `SOLVER_EXCEPTION`/`INTERNAL` | 求解器内部异常（正常不会发生） |

服务对 `OPTIONS` 预检返回 204，并带 `Access-Control-Allow-Origin: *`。

## 2. `GET /healthz`

健康检查，返回 `{"ok":true,"service":...,"version":...,"grid_interior":127,...}`。
CLI 与容器 HEALTHCHECK 可用：

```bash
./build/membrane-cli --healthcheck http://127.0.0.1:8080/healthz
```

服务二进制自身也支持同一探针模式（Docker `HEALTHCHECK` 使用）：

```bash
/membrane-service --healthcheck http://127.0.0.1:8080/healthz
```

## 3. `GET /api/v1/info`

模型、默认参数与路由列表（同 `/healthz` 信息体）。`GET /` 返回中文使用说明页。

## 4. `GET /api/v1/trial/raise-unload`

运行内置试算数据集 `data/trial_raise_unload.json`（路径可用环境变量
`MEMBRANE_TRIAL_FILE` 或 `MEMBRANE_DATA_DIR` 覆盖），返回两个工况的完整响应、
逐项检查结果与 `all_checks_passed`。等价命令行：

```bash
./build/membrane-cli trial data/trial_raise_unload.json   # 检查失败时退出码 1
```

试算结论：仅把 A 墩容许下挠由 0.050 m 调小到 0.010 m（物理上调高 40 mm），
A 反力 20.70→68.36 N，相邻 B 墩由 8.76 N 接触变为 **0 N 脱离**。

## 5. 命令行与库接口

- CLI：`membrane-cli [solve] [request.json]`（无参数或 `-` 读 stdin）；
  `membrane-cli trial [trial.json]`；`membrane-cli --healthcheck URL`；
  `membrane-cli --version`。
- C++ API：`#include "membrane/contact_solver.hpp"`，调用
  `membrane::solve(const membrane::SolveRequest&)` 返回 `membrane::SolveResult`。
- C ABI：`#include "membrane/membrane_c.h"`，`membrane_solve()` /
  `membrane_solve_json()`，结果用 `membrane_free_result()` /
  `membrane_free_string()` 释放。
- JSON 门面：`membrane::solveJson(const std::string&)` 返回
  `membrane::JsonResponse{http_status, body}`，HTTP 服务与 CLI 均经由它，
  因此三种入口的 schema 与数值完全一致。

## 6. 数值约定（与离散参考解对齐）

- 五点算子：`K = T·L5`，对角 `4T`、内邻点 `-T`；边界零值项直接省略
  （等价于 Dirichlet `w=0`）。
- 压力以节点合力形式进入：右端 `f_q = p·h²`；墩反力 `R_k`（N）以
  `K w = f - Σ R_k e_{q_k}` 进入。该约定下报告的 `reaction_n` 即墩对膜的
  向上作用力（牛顿），与 `p·L²` 量级的总载荷平衡。
- 线性求解：矩阵-free CG，相对残差目标 `1e-14`；接触主动集小系统（≤4 阶）
  部分主元高斯消元；主动集枚举全部 `2^m` 组合并按 KKT 可行性选取。
- 参考验证：测试中的谱参考解对同一矩阵做完整正弦模对角化，与生产路径
  场误差 ≤ 1e-14 m、反力误差 ≤ 1e-11 N。
