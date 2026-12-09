// crush_runner.cpp — bundled crushable-shim trial dataset runner.
#include "crush_runner.hpp"

#include "json_min.hpp"
#include "membrane/json_api.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <vector>

namespace membrane {

using json::Value;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const Value* levelResponse(const Value& report, int level) {
    const Value* levels = report.find("levels");
    if (levels == nullptr || levels->type != Value::ARR) return nullptr;
    for (const Value& lv : levels->array) {
        const Value* ln = lv.find("level");
        if (ln && ln->type == Value::NUM &&
            static_cast<int>(ln->number) == level)
            return &lv;
    }
    return nullptr;
}

const Value* shimInLevel(const Value& level, const std::string& id) {
    const Value* shims = level.find("shims");
    if (shims == nullptr || shims->type != Value::ARR) return nullptr;
    for (const Value& s : shims->array) {
        const Value* sid = s.find("id");
        if (sid && sid->type == Value::STR && sid->string == id)
            return &s;
    }
    return nullptr;
}

double shimNum(const Value& level, const std::string& id,
               const char* key, bool* found) {
    const Value* s = shimInLevel(level, id);
    if (s == nullptr) {
        if (found) *found = false;
        return 0.0;
    }
    const Value* v = s->find(key);
    if (found) *found = v != nullptr && v->type == Value::NUM;
    return v && v->type == Value::NUM ? v->number : 0.0;
}

std::string shimState(const Value& level, const std::string& id,
                      bool* found) {
    const Value* s = shimInLevel(level, id);
    if (s == nullptr) {
        if (found) *found = false;
        return {};
    }
    const Value* v = s->find("state");
    if (found) *found = v != nullptr && v->type == Value::STR;
    return v && v->type == Value::STR ? v->string : std::string();
}

Value evaluateCrushCheck(const Value& check, const Value& report,
                         bool& passed) {
    Value result;
    result.type = Value::OBJ;
    result.object.emplace_back("check", Value(json::dump(check)));
    passed = true;
    Value details(Value::ARR);
    auto fail = [&](const std::string& msg) {
        passed = false;
        details.array.emplace_back(Value(msg));
    };

    const Value* lvVal = check.find("level");
    if (lvVal == nullptr || lvVal->type != Value::NUM) {
        fail("check requires an integer 'level'");
        result.object.emplace_back("passed", Value(false));
        result.object.emplace_back("details", std::move(details));
        return result;
    }
    const int level = static_cast<int>(lvVal->number);
    const Value* lv = levelResponse(report, level);
    if (lv == nullptr) {
        fail("level " + std::to_string(level) + " missing from response");
        result.object.emplace_back("passed", Value(false));
        result.object.emplace_back("details", std::move(details));
        return result;
    }

    const double kRTol = 0.01;   // N (task acceptance tolerance)
    const double kCTol = 0.01;   // mm (task acceptance tolerance)

    // states: {id: "detached"|"rigid"|"yielding"}
    if (const Value* st = check.find("states");
        st && st->type == Value::OBJ) {
        for (const auto& kv : st->object) {
            bool found = false;
            std::string got = shimState(*lv, kv.first, &found);
            if (!found) fail("shim '" + kv.first + "' missing at level " +
                             std::to_string(level));
            else if (got != kv.second.string)
                fail("shim '" + kv.first + "' state expected " +
                     kv.second.string + " got " + got);
        }
    }
    // reactions_n: {id: expected N} within 0.01 N
    if (const Value* rr = check.find("reactions_n");
        rr && rr->type == Value::OBJ) {
        for (const auto& kv : rr->object) {
            bool found = false;
            double got = shimNum(*lv, kv.first, "reaction_n", &found);
            if (!found)
                fail("shim '" + kv.first + "' missing at level " +
                     std::to_string(level));
            else if (std::fabs(got - kv.second.number) > kRTol)
                fail("shim '" + kv.first + "' reaction expected " +
                     std::to_string(kv.second.number) + " N got " +
                     std::to_string(got) + " N");
        }
    }
    // reactions_only: [id, ...] — every other shim must be detached (R=0)
    if (const Value* ro = check.find("reactions_only");
        ro && ro->type == Value::ARR) {
        const Value* shims = lv->find("shims");
        const std::vector<Value>& shimArr =
            (shims && shims->type == Value::ARR) ? shims->array
                                                 : std::vector<Value>{};
        for (const Value& s : shimArr) {
            const Value* sidVal = s.find("id");
            const Value* rVal = s.find("reaction_n");
            const std::string sid =
                sidVal && sidVal->type == Value::STR ? sidVal->string : "";
            double r = rVal ? rVal->asNumber() : 0.0;
            bool wanted = false;
            for (const Value& idv : ro->array)
                if (idv.asString() == sid) wanted = true;
            if (!wanted && std::fabs(r) > 1e-9)
                fail("shim '" + sid + "' must be detached (R=0) at level " +
                     std::to_string(level) + ", got R=" +
                     std::to_string(r));
            if (wanted && r <= 0.0)
                fail("shim '" + sid + "' must carry load at level " +
                     std::to_string(level));
        }
    }
    // permanent_compression_mm: {id: expected mm} within 0.01 mm
    if (const Value* cc = check.find("permanent_compression_mm");
        cc && cc->type == Value::OBJ) {
        for (const auto& kv : cc->object) {
            bool found = false;
            double got = shimNum(*lv, kv.first,
                                 "permanent_compression_mm", &found);
            if (!found)
                fail("shim '" + kv.first + "' missing at level " +
                     std::to_string(level));
            else if (std::fabs(got - kv.second.number) > kCTol)
                fail("shim '" + kv.first +
                     "' permanent compression expected " +
                     std::to_string(kv.second.number) + " mm got " +
                     std::to_string(got) + " mm");
        }
    }
    // detached / rigid / yielding id lists.
    auto stateList = [&](const char* key, const std::string& want) {
        const Value* arr = check.find(key);
        if (arr == nullptr || arr->type != Value::ARR) return;
        for (const Value& idv : arr->array) {
            bool found = false;
            std::string got = shimState(*lv, idv.asString(), &found);
            if (!found || got != want)
                fail("shim '" + idv.asString() + "' expected state " +
                     want + " at level " + std::to_string(level) +
                     ", got " + (found ? got : std::string("<missing>")));
        }
    };
    stateList("detached", "detached");
    stateList("rigid", "rigid");
    stateList("yielding", "yielding");

    result.object.emplace_back("passed", Value(passed));
    result.object.emplace_back("details", std::move(details));
    return result;
}

}  // namespace

std::string locateCrushTrialFile() {
    if (const char* env = std::getenv("MEMBRANE_CRUSH_TRIAL_FILE");
        env != nullptr && *env)
        return env;
    if (const char* env = std::getenv("MEMBRANE_TRIAL_FILE");
        env != nullptr && *env) {
        std::string p = env;
        // An explicit raise-unload path is not a crush dataset; only accept
        // an override that actually names a crush file.
        if (p.find("crush") != std::string::npos &&
            std::ifstream(p).good())
            return p;
    }
    if (const char* dir = std::getenv("MEMBRANE_DATA_DIR");
        dir != nullptr && *dir) {
        std::string p = std::string(dir) + "/trial_crush_shims.json";
        if (std::ifstream(p).good()) return p;
    }
    for (const std::string p :
         {"data/trial_crush_shims.json", "/data/trial_crush_shims.json",
          "./trial_crush_shims.json"}) {
        if (std::ifstream(p).good()) return p;
    }
    char exePath[4096];
    ssize_t n = ::readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (n > 0) {
        exePath[n] = '\0';
        std::string exe(exePath);
        size_t slash = exe.find_last_of('/');
        std::string exeDir = slash == std::string::npos ? "."
                                                        : exe.substr(0, slash);
        for (const std::string& p :
             {exeDir + "/../data/trial_crush_shims.json",
              exeDir + "/data/trial_crush_shims.json"}) {
            if (std::ifstream(p).good()) return p;
        }
    }
    return "data/trial_crush_shims.json";  // default (may not exist)
}

TrialReport runCrushTrialJson(const std::string& trialJson) {
    TrialReport report;
    Value doc;
    std::string err;
    if (!json::parse(trialJson, doc, err)) {
        report.http_status = 400;
        Value e;
        e.type = Value::OBJ;
        e.object.emplace_back("ok", Value(false));
        e.object.emplace_back(
            "error", Value(std::string("invalid trial JSON: ") + err));
        report.body = json::dump(e);
        return report;
    }
    const Value* reqVal = doc.find("request");
    if (doc.type != Value::OBJ || reqVal == nullptr) {
        report.http_status = 400;
        report.body =
            "{\"ok\":false,\"error\":\"crush trial dataset needs a "
            "'request' object\"}";
        return report;
    }

    Value out;
    out.type = Value::OBJ;
    out.object.emplace_back("ok", Value(true));
    if (const Value* id = doc.find("trial_id"))
        out.object.emplace_back("trial_id", *id);
    if (const Value* title = doc.find("title"))
        out.object.emplace_back("title", *title);
    if (const Value* desc = doc.find("description"))
        out.object.emplace_back("description", *desc);

    JsonResponse jr = solveCrushJson(json::dump(*reqVal));
    Value respVal;
    std::string perr;
    json::parse(jr.body, respVal, perr);
    out.object.emplace_back("request", *reqVal);
    out.object.emplace_back("response", respVal);
    if (jr.http_status != 200)
        report.all_checks_passed = false;

    Value checkResults(Value::ARR);
    bool allPassed = jr.http_status == 200;
    if (const Value* checks = doc.find("checks");
        checks && checks->type == Value::ARR) {
        for (const Value& chk : checks->array) {
            bool passed = false;
            Value cr = evaluateCrushCheck(chk, respVal, passed);
            checkResults.array.emplace_back(std::move(cr));
            allPassed = allPassed && passed;
        }
    }
    out.object.emplace_back("check_results", std::move(checkResults));
    out.object.emplace_back("all_checks_passed", Value(allPassed));

    report.http_status = jr.http_status == 200 ? 200 : jr.http_status;
    report.all_checks_passed = allPassed;
    report.body = json::dump(out);
    return report;
}

TrialReport runCrushTrialFile(const std::string& path) {
    std::string text = readFile(path);
    if (text.empty()) {
        TrialReport r;
        r.http_status = 404;
        r.body =
            "{\"ok\":false,\"error\":\"crush trial dataset not found: " +
            json::dump(Value(path)) + "\"}";
        return r;
    }
    return runCrushTrialJson(text);
}

}  // namespace membrane
