// server_main.cpp — contact calculation service entry point.
//
// Usage: membrane-service [--port P] [--ports P1,P2] [--data-dir D]
// Environment: MEMBRANE_PORT, MEMBRANE_PORTS, MEMBRANE_DATA_DIR,
//              MEMBRANE_TRIAL_FILE.
#include "http_server.hpp"
#include "trial_runner.hpp"
#include "crush_runner.hpp"
#include "membrane/json_api.hpp"
#include "membrane/contact_solver.hpp"

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

std::string htmlLanding() {
    return R"HTML(<!doctype html>
<html lang="zh-CN">
<head><meta charset="utf-8"><title>Membrane Contact Solver</title>
<style>body{font-family:system-ui,sans-serif;max-width:860px;margin:2rem auto;
padding:0 1rem;color:#1a2230;line-height:1.55}code,pre{background:#f2f4f8;
border-radius:6px;padding:.15em .4em}pre{padding:1rem;overflow:auto}
h1{font-size:1.5rem} .tag{display:inline-block;background:#e6f4ea;color:#1e6b3a;
border-radius:999px;padding:.1rem .8rem;font-size:.85rem}</style></head>
<body>
<h1>真空夹具膜接触求解服务 <span class="tag">C++ five-point membrane · 127×127</span></h1>
<p>方膜边长 1 m，均匀张力 1000 N/m，四边下挠为零；五点小挠度差分模型，
127×127 等距内点（h = 1/128 m）。限位墩为单侧接触：w_k ≤ δ_k，
R_k ≥ 0，脱离时 R_k = 0。</p>
<h2>POST /solve</h2>
<pre>curl -s -X POST http://127.0.0.1:8080/solve -H 'Content-Type: application/json' -d '{
  "pressure_pa": 1000,
  "posts": [
    {"id": "center", "x_m": 0.5, "y_m": 0.5, "allowable_deflection_m": 0.02}
  ]
}'</pre>
<p>返回 <code>deflection_field_m</code>（127×127 各点下挠）、
<code>max_deflection_m</code> 与 <code>posts[].reaction_n</code>。</p>
<h2>其他路由</h2>
<ul>
<li><code>GET /healthz</code> — 健康检查（含版本）</li>
<li><code>GET /api/v1/info</code> — 模型与接口信息</li>
<li><code>GET /api/v1/trial/raise-unload</code> — “只调高一个墩使另一墩卸载”试算</li>
<li><code>POST /api/v1/crush-trial</code> — 压溃垫试算（保压序列 + 各垫屈服力，
返回每级各墩反力与各垫累计永久压缩量）</li>
<li><code>GET /api/v1/trial/crush-shims</code> — 内置双墩压溃垫试算（800/1000/800/0 Pa）</li>
</ul>
<p>完整说明见仓库 <code>README.md</code> 与 <code>docs/API.md</code>。
C++ 工装程序可直接链接 <code>libmembrane_contact.a</code>（头文件
<code>membrane/contact_solver.hpp</code>、<code>membrane/membrane_c.h</code>）。</p>
</body></html>)HTML";
}

std::vector<uint16_t> parsePorts(int argc, char** argv) {
    std::vector<uint16_t> ports;
    auto add = [&](const std::string& s) {
        if (s.empty()) return;
        int v = std::atoi(s.c_str());
        if (v > 0 && v <= 65535) {
            bool dup = false;
            for (uint16_t p : ports) if (static_cast<int>(p) == v) dup = true;
            if (!dup) ports.push_back(static_cast<uint16_t>(v));
        }
    };
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if ((a == "--port" || a == "-p") && i + 1 < argc) add(argv[++i]);
        else if (a.rfind("--port=", 0) == 0) add(a.substr(7));
        else if (a == "--ports" && i + 1 < argc) {
            std::string list = argv[++i];
            size_t start = 0;
            while (start <= list.size()) {
                size_t comma = list.find(',', start);
                add(list.substr(start, comma == std::string::npos
                                             ? std::string::npos
                                             : comma - start));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        } else if (a.rfind("--ports=", 0) == 0) {
            std::string list = a.substr(8);
            size_t start = 0;
            while (start <= list.size()) {
                size_t comma = list.find(',', start);
                add(list.substr(start, comma == std::string::npos
                                             ? std::string::npos
                                             : comma - start));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        } else if (a == "--data-dir" && i + 1 < argc) {
            setenv("MEMBRANE_DATA_DIR", argv[++i], 1);
        } else if (a == "--version") {
            std::cout << membrane::version() << "\n";
            std::exit(0);
        } else if (a == "--help" || a == "-h") {
            std::cout << "usage: membrane-service [--port P] [--ports P1,P2] "
                         "[--data-dir D]\n";
            std::exit(0);
        }
    }
    if (ports.empty()) {
        if (const char* e = std::getenv("MEMBRANE_PORTS")) {
            std::string list = e;
            size_t start = 0;
            while (start <= list.size()) {
                size_t comma = list.find(',', start);
                add(list.substr(start, comma == std::string::npos
                                             ? std::string::npos
                                             : comma - start));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        }
    }
    if (ports.empty()) {
        const char* e = std::getenv("MEMBRANE_PORT");
        if (e == nullptr || *e == '\0') e = std::getenv("PORT");
        add(e ? e : "8080");
        // Convention-friendly secondary port for test clients that default
        // to the common FastAPI-style 8000.
        if (ports.size() == 1 && ports[0] == 8080) add("8000");
    }
    return ports;
}

}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, SIG_DFL);
    std::signal(SIGTERM, SIG_DFL);

    // Container health-probe mode: membrane-service --healthcheck URL
    // performs a one-shot GET and exits 0/1 (used by Docker HEALTHCHECK).
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--healthcheck" && i + 1 < argc)
            return membrane::http::healthCheck(argv[i + 1]) ? 0 : 1;
    }

    std::vector<uint16_t> ports = parsePorts(argc, argv);
    std::cout << membrane::version() << "\n";

    membrane::http::Handler handler =
        [](const std::string& method, const std::string& target,
           const std::string& body) -> membrane::http::Response {
        std::string path = target;
        if (size_t q = path.find('?'); q != std::string::npos)
            path = path.substr(0, q);

        membrane::http::Response r;
        if (method == "GET" &&
            (path == "/healthz" || path == "/health" || path == "/ready")) {
            r.status = 200;
            r.body = membrane::healthJson();
            return r;
        }
        if (method == "GET" &&
            (path == "/api/v1/info" || path == "/info")) {
            r.status = 200;
            r.body = membrane::healthJson();
            return r;
        }
        if (method == "GET" && path == "/") {
            r.status = 200;
            r.content_type = "text/html; charset=utf-8";
            r.body = htmlLanding();
            return r;
        }
        if (method == "GET" && path == "/api/v1/trial/raise-unload") {
            membrane::TrialReport tr =
                membrane::runTrialFile(membrane::locateTrialFile());
            r.status = tr.http_status;
            r.body = tr.body;
            return r;
        }
        if (method == "GET" &&
            (path == "/api/v1/trial/crush-shims" ||
             path == "/api/v1/trial/crush")) {
            membrane::TrialReport tr =
                membrane::runCrushTrialFile(
                    membrane::locateCrushTrialFile());
            r.status = tr.http_status;
            r.body = tr.body;
            return r;
        }
        if (method == "POST" &&
            (path == "/crush-trial" || path == "/api/v1/crush-trial" ||
             path == "/api/crush-trial" || path == "/crush" ||
             path == "/api/v1/crush" ||
             path == "/api/v1/contact/crush-trial")) {
            membrane::JsonResponse jr = membrane::solveCrushJson(body);
            r.status = jr.http_status;
            r.body = jr.body;
            return r;
        }
        if (method == "POST" &&
            (path == "/solve" || path == "/api/v1/solve" ||
             path == "/api/v1/contact" || path == "/contact" ||
             path == "/api/solve" || path == "/api/contact/solve" ||
             path == "/calculate" || path == "/api/calculate")) {
            membrane::JsonResponse jr = membrane::solveJson(body);
            r.status = jr.http_status;
            r.body = jr.body;
            return r;
        }
        r.status = 404;
        r.content_type = "application/json; charset=utf-8";
        r.body = "{\"ok\":false,\"error\":{\"code\":\"NOT_FOUND\",\"path\":\"" +
                 path + "\"}}";
        return r;
    };

    return membrane::http::runServer(ports, handler);
}
