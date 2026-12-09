// trial_runner.cpp
#include "trial_runner.hpp"

#include "json_min.hpp"
#include "membrane/json_api.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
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

const Value* findPost(const Value& response, const std::string& id) {
    const Value* posts = response.find("posts");
    if (posts == nullptr || posts->type != Value::ARR) return nullptr;
    for (const Value& p : posts->array) {
        if (const Value* pid = p.find("id"))
            if (pid->type == Value::STR && pid->string == id) return &p;
    }
    return nullptr;
}

double reactionOf(const Value& response, const std::string& id, bool* found) {
    const Value* p = findPost(response, id);
    if (p == nullptr) {
        if (found) *found = false;
        return 0.0;
    }
    if (found) *found = true;
    const Value* r = p->find("reaction_n");
    return r && r->type == Value::NUM ? r->number : 0.0;
}

bool contactOf(const Value& response, const std::string& id) {
    const Value* p = findPost(response, id);
    if (p == nullptr) return false;
    const Value* c = p->find("contact");
    return c && c->type == Value::BOOL && c->boolean;
}

// Evaluate one check object against the named case responses.
Value evaluateCheck(const Value& check,
                    const std::vector<std::pair<std::string, Value>>& responses,
                    bool& passed) {
    Value result;
    result.type = Value::OBJ;
    result.object.emplace_back("check", Value(json::dump(check)));
    passed = true;
    Value details(Value::ARR);

    auto responseFor = [&](const std::string& name) -> const Value* {
        for (const auto& kv : responses)
            if (kv.first == name) return &kv.second;
        return nullptr;
    };

    std::string caseName;
    if (const Value* c = check.find("case"); c && c->type == Value::STR)
        caseName = c->string;
    const Value* resp = responseFor(caseName);
    if (resp == nullptr) {
        passed = false;
        details.array.emplace_back(
            Value(std::string("unknown case '") + caseName + "'"));
        result.object.emplace_back("passed", Value(false));
        result.object.emplace_back("details", std::move(details));
        return result;
    }
    if (const Value* ok = resp->find("ok"); ok == nullptr ||
        ok->type != Value::BOOL || !ok->boolean) {
        passed = false;
        details.array.emplace_back(Value(std::string("case solve failed")));
    }

    auto fail = [&](const std::string& msg) {
        passed = false;
        details.array.emplace_back(Value(msg));
    };

    // posts_contact: {id: bool}
    if (const Value* pc = check.find("posts_contact"); pc &&
        pc->type == Value::OBJ) {
        for (const auto& kv : pc->object) {
            bool want = kv.second.asBool();
            bool got = contactOf(*resp, kv.first);
            if (got != want)
                fail("post '" + kv.first + "' contact expected " +
                     (want ? "true" : "false") + " got " +
                     (got ? "true" : "false"));
        }
    }
    // posts_detached: [id, ...]
    if (const Value* pd = check.find("posts_detached"); pd &&
        pd->type == Value::ARR) {
        for (const Value& idv : pd->array) {
            std::string id = idv.asString();
            bool found = false;
            double r = reactionOf(*resp, id, &found);
            if (!found) fail("post '" + id + "' missing from response");
            else if (contactOf(*resp, id) || std::fabs(r) > 1e-6)
                fail("post '" + id +
                     "' expected detached with reaction 0, got R=" +
                     std::to_string(r));
        }
    }
    // reaction_gt_n / reaction_lt_n / reaction_eq_zero
    if (const Value* rg = check.find("reaction_gt_n"); rg &&
        rg->type == Value::OBJ) {
        for (const auto& kv : rg->object) {
            double lim = kv.second.asNumber();
            bool found = false;
            double r = reactionOf(*resp, kv.first, &found);
            if (!found || !(r > lim))
                fail("post '" + kv.first + "' reaction " +
                     std::to_string(r) + " not > " + std::to_string(lim));
        }
    }
    if (const Value* rl = check.find("reaction_lt_n"); rl &&
        rl->type == Value::OBJ) {
        for (const auto& kv : rl->object) {
            double lim = kv.second.asNumber();
            bool found = false;
            double r = reactionOf(*resp, kv.first, &found);
            if (!found || !(r < lim))
                fail("post '" + kv.first + "' reaction " +
                     std::to_string(r) + " not < " + std::to_string(lim));
        }
    }
    if (const Value* rz = check.find("reaction_eq_zero"); rz &&
        rz->type == Value::ARR) {
        for (const Value& idv : rz->array) {
            std::string id = idv.asString();
            bool found = false;
            double r = reactionOf(*resp, id, &found);
            if (!found || std::fabs(r) > 1e-6)
                fail("post '" + id + "' reaction must be 0, got " +
                     std::to_string(r));
        }
    }
    // unload: {post, from} — the headline trial phenomenon.
    if (const Value* ul = check.find("unload"); ul && ul->type == Value::OBJ) {
        std::string postId = ul->find("post")->asString("");
        std::string fromCase = ul->find("from")->asString("");
        const Value* fromResp = responseFor(fromCase);
        bool fFound = false, tFound = false;
        double rFrom = fromResp ? reactionOf(*fromResp, postId, &fFound) : 0.0;
        double rTo = reactionOf(*resp, postId, &tFound);
        if (!fFound || !(rFrom > 0.01))
            fail("unload precondition: post '" + postId +
                 "' must carry > 0.01 N in case '" + fromCase +
                 "' (got " + std::to_string(rFrom) + ")");
        if (!tFound || contactOf(*resp, postId) || std::fabs(rTo) > 1e-6)
            fail("post '" + postId +
                 "' must be unloaded (R=0, detached) in case '" +
                 caseName + "' (got R=" + std::to_string(rTo) + ")");
    }

    result.object.emplace_back("passed", Value(passed));
    result.object.emplace_back("details", std::move(details));
    return result;
}

}  // namespace

std::string locateTrialFile() {
    if (const char* env = std::getenv("MEMBRANE_TRIAL_FILE");
        env != nullptr && *env)
        return env;
    if (const char* dir = std::getenv("MEMBRANE_DATA_DIR");
        dir != nullptr && *dir) {
        std::string p = std::string(dir) + "/trial_raise_unload.json";
        if (std::ifstream(p).good()) return p;
    }
    for (const std::string p :
         {"data/trial_raise_unload.json", "/data/trial_raise_unload.json",
          "./trial_raise_unload.json"}) {
        if (std::ifstream(p).good()) return p;
    }
    // Look next to the executable (build/bin or install layouts).
    char exePath[4096];
    ssize_t n = ::readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (n > 0) {
        exePath[n] = '\0';
        std::string exe(exePath);
        size_t slash = exe.find_last_of('/');
        std::string exeDir = slash == std::string::npos ? "."
                                                        : exe.substr(0, slash);
        for (const std::string& p :
             {exeDir + "/../data/trial_raise_unload.json",
              exeDir + "/data/trial_raise_unload.json"}) {
            if (std::ifstream(p).good()) return p;
        }
    }
    return "data/trial_raise_unload.json";  // default (may not exist)
}

TrialReport runTrialJson(const std::string& trialJson) {
    TrialReport report;
    Value doc;
    std::string err;
    if (!json::parse(trialJson, doc, err)) {
        report.http_status = 400;
        Value e;
        e.type = Value::OBJ;
        e.object.emplace_back("ok", Value(false));
        e.object.emplace_back("error", Value(std::string("invalid trial JSON: ") + err));
        report.body = json::dump(e);
        return report;
    }
    if (doc.type != Value::OBJ || doc.find("cases") == nullptr ||
        doc.find("cases")->type != Value::ARR) {
        report.http_status = 400;
        report.body = "{\"ok\":false,\"error\":\"trial dataset needs a 'cases' array\"}";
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

    std::vector<std::pair<std::string, Value>> responses;
    Value casesOut(Value::ARR);
    bool allSolved = true;
    for (const Value& c : doc.find("cases")->array) {
        std::string name = c.find("name") ? c.find("name")->asString("case")
                                          : "case";
        const Value* req = c.find("request");
        Value caseOut;
        caseOut.type = Value::OBJ;
        caseOut.object.emplace_back("name", Value(name));
        if (const Value* d = c.find("description"))
            caseOut.object.emplace_back("description", *d);
        JsonResponse jr = solveJson(req ? json::dump(*req) : "{}");
        Value respVal;
        std::string perr;
        json::parse(jr.body, respVal, perr);
        responses.emplace_back(name, std::move(respVal));
        caseOut.object.emplace_back("response", responses.back().second);
        if (jr.http_status != 200) allSolved = false;
        casesOut.array.emplace_back(std::move(caseOut));
    }
    out.object.emplace_back("cases", std::move(casesOut));

    Value checkResults(Value::ARR);
    bool allPassed = allSolved;
    if (const Value* checks = doc.find("checks"); checks &&
        checks->type == Value::ARR) {
        for (const Value& chk : checks->array) {
            bool passed = false;
            Value cr = evaluateCheck(chk, responses, passed);
            checkResults.array.emplace_back(std::move(cr));
            allPassed = allPassed && passed;
        }
    }
    out.object.emplace_back("check_results", std::move(checkResults));
    out.object.emplace_back("all_checks_passed", Value(allPassed));

    report.all_checks_passed = allPassed;
    report.body = json::dump(out);
    return report;
}

TrialReport runTrialFile(const std::string& path) {
    std::string text = readFile(path);
    if (text.empty()) {
        TrialReport r;
        r.http_status = 404;
        r.body = "{\"ok\":false,\"error\":\"trial dataset not found: " +
                 json::dump(Value(path)) + "\"}";
        return r;
    }
    return runTrialJson(text);
}

}  // namespace membrane
