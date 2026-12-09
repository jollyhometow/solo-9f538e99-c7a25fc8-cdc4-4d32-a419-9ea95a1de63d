// membrane_c.cpp — C ABI implementation.
#include "membrane/membrane_c.h"
#include "membrane/contact_solver.hpp"
#include "membrane/crush_solver.hpp"
#include "membrane/json_api.hpp"

#include <cstdlib>
#include <cstring>
#include <string>

using namespace membrane;

extern "C" {

const char* membrane_version_c(void) { return version(); }

void membrane_free_result(membrane_result_c* r) {
    if (r == nullptr) return;
    std::free(r->post_i);
    std::free(r->post_j);
    std::free(r->post_x_m);
    std::free(r->post_y_m);
    std::free(r->post_allowable_m);
    std::free(r->post_deflection_m);
    std::free(r->post_reaction_n);
    std::free(r->post_contact);
    std::free(r->field);
    std::memset(r, 0, sizeof(*r));
}

int membrane_solve(const membrane_request_c* req, membrane_result_c* out) {
    if (req == nullptr || out == nullptr || req->struct_size !=
        static_cast<int>(sizeof(membrane_request_c)))
        return -1;
    std::memset(out, 0, sizeof(*out));
    std::snprintf(out->version, sizeof(out->version), "%s", version());

    SolveRequest sr;
    sr.pressure_pa = req->pressure_pa;
    sr.tension_n_per_m = req->tension_n_per_m > 0.0
                             ? req->tension_n_per_m
                             : kDefaultTensionNPerM;
    sr.grid_n = req->grid_n > 0 ? req->grid_n : kDefaultGridN;
    sr.include_field = req->include_field != 0;
    if (req->num_posts < 1 || req->num_posts > MEMBRANE_MAX_POSTS ||
        req->posts == nullptr) {
        std::snprintf(out->error, sizeof(out->error),
                      "num_posts must be in 1..4");
        return 0;
    }
    for (int k = 0; k < req->num_posts; ++k) {
        const membrane_post_c& cp = req->posts[k];
        PostSpec ps;
        ps.id = cp.id != nullptr ? cp.id : ("P" + std::to_string(k + 1));
        ps.i = cp.i;
        ps.j = cp.j;
        ps.x_m = cp.x_m;
        ps.y_m = cp.y_m;
        ps.allowable_m = cp.allowable_deflection_m;
        sr.posts.push_back(ps);
    }

    SolveResult res = solve(sr);
    if (!res.ok) {
        std::snprintf(out->error, sizeof(out->error), "%s", res.error.c_str());
        return 0;
    }

    out->ok = 1;
    out->grid_n = res.grid_n;
    out->spacing_m = res.spacing_m;
    out->max_deflection_m = res.max_deflection_m;
    out->max_i = res.max_i;
    out->max_j = res.max_j;
    out->max_x_m = res.max_x_m;
    out->max_y_m = res.max_y_m;
    out->num_posts = static_cast<int>(res.posts.size());
    out->peak_rss_kb = res.peak_rss_kb;
    out->sum_post_reactions_n = res.sum_post_reactions_n;
    out->boundary_reaction_n = res.boundary_reaction_n;

    const int m = out->num_posts;
    auto allocD = [](int n) -> double* {
        return static_cast<double*>(std::calloc(static_cast<size_t>(n),
                                                sizeof(double)));
    };
    auto allocI = [](int n) -> int* {
        return static_cast<int*>(std::calloc(static_cast<size_t>(n),
                                             sizeof(int)));
    };
    out->post_i = allocI(m);
    out->post_j = allocI(m);
    out->post_contact = allocI(m);
    out->post_x_m = allocD(m);
    out->post_y_m = allocD(m);
    out->post_allowable_m = allocD(m);
    out->post_deflection_m = allocD(m);
    out->post_reaction_n = allocD(m);
    for (int k = 0; k < m; ++k) {
        const PostResult& pr = res.posts[k];
        out->post_i[k] = pr.i;
        out->post_j[k] = pr.j;
        out->post_contact[k] = pr.contact ? 1 : 0;
        out->post_x_m[k] = pr.x_m;
        out->post_y_m[k] = pr.y_m;
        out->post_allowable_m[k] = pr.allowable_m;
        out->post_deflection_m[k] = pr.deflection_m;
        out->post_reaction_n[k] = pr.reaction_n;
    }

    if (sr.include_field) {
        const size_t nf = static_cast<size_t>(res.grid_n) * res.grid_n;
        out->field = static_cast<double*>(std::malloc(nf * sizeof(double)));
        if (out->field == nullptr) {
            membrane_free_result(out);
            std::snprintf(out->error, sizeof(out->error),
                          "out of memory allocating field");
            return 0;
        }
        std::memcpy(out->field, res.field.data(), nf * sizeof(double));
    }
    return 0;
}

char* membrane_solve_json(const char* request_json) {
    if (request_json == nullptr) return nullptr;
    JsonResponse resp = solveJson(std::string(request_json));
    char* buf = static_cast<char*>(std::malloc(resp.body.size() + 1));
    if (buf == nullptr) return nullptr;
    std::memcpy(buf, resp.body.data(), resp.body.size());
    buf[resp.body.size()] = '\0';
    return buf;
}

void membrane_free_string(char* s) { std::free(s); }

char* membrane_solve_crush_json(const char* request_json) {
    if (request_json == nullptr) return nullptr;
    JsonResponse resp = solveCrushJson(std::string(request_json));
    char* buf = static_cast<char*>(std::malloc(resp.body.size() + 1));
    if (buf == nullptr) return nullptr;
    std::memcpy(buf, resp.body.data(), resp.body.size());
    buf[resp.body.size()] = '\0';
    return buf;
}

int membrane_solve_crush(const membrane_crush_request_c* req,
                         membrane_crush_result_c* out) {
    if (req == nullptr || out == nullptr ||
        req->struct_size != static_cast<int>(
                                sizeof(membrane_crush_request_c)))
        return -1;
    std::memset(out, 0, sizeof(*out));
    std::snprintf(out->version, sizeof(out->version), "%s", version());

    if (req->num_levels < 1 || req->num_levels > MEMBRANE_MAX_CRUSH_LEVELS ||
        req->pressure_levels_pa == nullptr) {
        std::snprintf(out->error, sizeof(out->error),
                      "num_levels must be in 1..32 with a levels array");
        return 0;
    }
    if (req->num_shims < 1 || req->num_shims > MEMBRANE_MAX_POSTS ||
        req->shims == nullptr) {
        std::snprintf(out->error, sizeof(out->error),
                      "num_shims must be in 1..4");
        return 0;
    }

    CrushTrialRequest cr;
    cr.pressure_levels_pa.assign(
        req->pressure_levels_pa,
        req->pressure_levels_pa + req->num_levels);
    cr.tension_n_per_m = req->tension_n_per_m > 0.0
                             ? req->tension_n_per_m
                             : kDefaultTensionNPerM;
    cr.grid_n = req->grid_n > 0 ? req->grid_n : kDefaultGridN;
    for (int k = 0; k < req->num_shims; ++k) {
        const membrane_shim_c& cs = req->shims[k];
        ShimSpec ss;
        ss.id = cs.id != nullptr ? cs.id
                                 : ("P" + std::to_string(k + 1));
        ss.i = cs.i;
        ss.j = cs.j;
        ss.x_m = cs.x_m;
        ss.y_m = cs.y_m;
        ss.initial_gap_m = cs.initial_gap_m;
        ss.yield_force_n = cs.yield_force_n;
        cr.shims.push_back(ss);
    }

    CrushTrialResult res = solveCrushTrial(cr);
    if (!res.ok) {
        std::snprintf(out->error, sizeof(out->error), "%s",
                      res.error.c_str());
        return 0;
    }

    out->ok = 1;
    out->grid_n = res.grid_n;
    out->spacing_m = res.spacing_m;
    out->num_levels = static_cast<int>(res.levels.size());
    out->num_shims = req->num_shims;
    out->peak_rss_kb = res.peak_rss_kb;

    const size_t cells =
        static_cast<size_t>(out->num_levels) * out->num_shims;
    auto allocD = [cells]() {
        return static_cast<double*>(std::calloc(cells, sizeof(double)));
    };
    auto allocI = [cells]() {
        return static_cast<int*>(std::calloc(cells, sizeof(int)));
    };
    out->reaction_n = allocD();
    out->deflection_m = allocD();
    out->permanent_compression_m = allocD();
    out->permanent_compression_mm = allocD();
    out->contact = allocI();
    out->yielding = allocI();
    if (!out->reaction_n || !out->deflection_m ||
        !out->permanent_compression_m || !out->permanent_compression_mm ||
        !out->contact || !out->yielding) {
        membrane_free_crush_result(out);
        std::snprintf(out->error, sizeof(out->error),
                      "out of memory allocating result tables");
        return 0;
    }

    for (int t = 0; t < out->num_levels; ++t) {
        const CrushLevelResult& lv = res.levels[t];
        for (int k = 0; k < out->num_shims; ++k) {
            const size_t idx = static_cast<size_t>(t) * out->num_shims + k;
            const ShimLevelResult& sr = lv.shims[k];
            out->reaction_n[idx] = sr.reaction_n;
            out->deflection_m[idx] = sr.deflection_m;
            out->permanent_compression_m[idx] =
                sr.permanent_compression_m;
            out->permanent_compression_mm[idx] =
                sr.permanent_compression_mm;
            out->contact[idx] = sr.contact ? 1 : 0;
            out->yielding[idx] = sr.yielding ? 1 : 0;
        }
    }
    return 0;
}

void membrane_free_crush_result(membrane_crush_result_c* r) {
    if (r == nullptr) return;
    std::free(r->reaction_n);
    std::free(r->deflection_m);
    std::free(r->permanent_compression_m);
    std::free(r->permanent_compression_mm);
    std::free(r->contact);
    std::free(r->yielding);
    std::memset(r, 0, sizeof(*r));
}

}  // extern "C"
