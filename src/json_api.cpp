// json_api.cpp — JSON schema mapping and response serialization.
#include "membrane/json_api.hpp"
#include "membrane/contact_solver.hpp"
#include "json_min.hpp"

#include <cmath>
#include <exception>
#include <string>
#include <vector>

namespace membrane {

using json::Value;

namespace {

const Value* pick(const Value& obj, std::initializer_list<const char*> keys) {
    if (obj.type != Value::OBJ) return nullptr;
    for (const char* k : keys) {
        if (const Value* v = obj.find(k)) return v;
    }
    return nullptr;
}

double numField(const Value& obj, std::initializer_list<const char*> keys,
                double fallback) {
    const Value* v = pick(obj, keys);
    if (v && v->type == Value::NUM) return v->number;
    return fallback;
}

bool boolField(const Value& obj, std::initializer_list<const char*> keys,
               bool fallback) {
    const Value* v = pick(obj, keys);
    if (v && v->type == Value::BOOL) return v->boolean;
    return fallback;
}

std::string strField(const Value& obj, std::initializer_list<const char*> keys,
                     const std::string& fallback = "") {
    const Value* v = pick(obj, keys);
    if (v && v->type == Value::STR) return v->string;
    return fallback;
}

JsonResponse errorResponse(int status, const std::string& code,
                           const std::string& message) {
    Value root;
    root.type = Value::OBJ;
    root.object.emplace_back("ok", Value(false));
    Value err;
    err.type = Value::OBJ;
    err.object.emplace_back("code", Value(code));
    err.object.emplace_back("message", Value(message));
    root.object.emplace_back("error", std::move(err));
    return {status, json::dump(root)};
}

Value postToJson(const PostResult& pr) {
    Value o;
    o.type = Value::OBJ;
    o.object.emplace_back("id", Value(pr.id));
    o.object.emplace_back("i", Value(pr.i));           // 1-based x index
    o.object.emplace_back("j", Value(pr.j));           // 1-based y index
    o.object.emplace_back("x_m", Value(pr.x_m));
    o.object.emplace_back("y_m", Value(pr.y_m));
    o.object.emplace_back("allowable_deflection_m",
                          Value(pr.allowable_m));
    o.object.emplace_back("deflection_m", Value(pr.deflection_m));
    o.object.emplace_back("reaction_n", Value(pr.reaction_n));
    o.object.emplace_back("contact", Value(pr.contact));
    o.object.emplace_back("status",
                          Value(pr.contact ? std::string("contact")
                                           : std::string("detached")));
    return o;
}

}  // namespace

std::string healthJson() {
    Value root;
    root.type = Value::OBJ;
    root.object.emplace_back("ok", Value(true));
    root.object.emplace_back("service",
                             Value(std::string("membrane-contact-solver")));
    root.object.emplace_back("version", Value(std::string(version())));
    root.object.emplace_back("model",
                             Value(std::string("five-point-small-deflection-membrane")));
    root.object.emplace_back("grid_interior", Value(kDefaultGridN));
    root.object.emplace_back("spacing_m", Value(1.0 / (kDefaultGridN + 1)));
    root.object.emplace_back("tension_n_per_m",
                             Value(kDefaultTensionNPerM));
    root.object.emplace_back("pressure_range_pa",
                             Value(json::Value::ARR));
    root.object.back().second.array.emplace_back(Value(0.0));
    root.object.back().second.array.emplace_back(Value(kMaxPressurePa));
    root.object.emplace_back("post_count_range", Value(json::Value::ARR));
    root.object.back().second.array.emplace_back(Value(1));
    root.object.back().second.array.emplace_back(Value(kMaxPosts));
    root.object.emplace_back("endpoints", Value(json::Value::ARR));
    auto& eps = root.object.back().second.array;
    eps.emplace_back(Value(std::string("POST /solve")));
    eps.emplace_back(Value(std::string("POST /api/v1/solve")));
    eps.emplace_back(Value(std::string("GET /healthz")));
    eps.emplace_back(Value(std::string("GET /api/v1/info")));
    eps.emplace_back(Value(std::string("GET /api/v1/trial/raise-unload")));
    return json::dump(root);
}

JsonResponse solveJson(const std::string& requestJson) {
    Value req;
    std::string parseErr;
    if (!json::parse(requestJson, req, parseErr))
        return errorResponse(400, "INVALID_JSON", parseErr);
    if (req.type != Value::OBJ)
        return errorResponse(400, "INVALID_REQUEST",
                             "request body must be a JSON object");

    SolveRequest sr;
    sr.pressure_pa = numField(
        req, {"pressure_pa", "pressure_difference_pa", "pressure", "dp_pa",
              "dp", "p"},
        std::nan(""));
    if (!std::isfinite(sr.pressure_pa))
        return errorResponse(400, "MISSING_FIELD",
                             "pressure_pa (downward differential, 0..1000 Pa) is required");
    sr.tension_n_per_m = numField(
        req, {"tension_n_per_m", "membrane_tension_n_per_m", "tension", "T"},
        kDefaultTensionNPerM);
    sr.grid_n = static_cast<int>(numField(
        req, {"grid_n", "grid_points", "grid_size", "grid",
              "n_interior"},
        kDefaultGridN));
    sr.side_m = numField(req, {"side_m", "side", "length_m"}, kDefaultSideM);
    sr.include_field = boolField(
        req, {"include_field", "return_field", "field"}, true);

    const Value* postsVal = pick(
        req, {"posts", "limit_posts", "stops", "piers", "supports"});
    if (postsVal == nullptr)
        return errorResponse(400, "MISSING_FIELD",
                             "posts array (1..4 limit posts) is required");
    if (postsVal->type != Value::ARR)
        return errorResponse(400, "INVALID_REQUEST", "'posts' must be an array");
    if (postsVal->array.size() < 1 || postsVal->array.size() > kMaxPosts)
        return errorResponse(400, "INVALID_REQUEST",
                             "posts must contain 1..4 entries");

    for (size_t k = 0; k < postsVal->array.size(); ++k) {
        const Value& po = postsVal->array[k];
        if (po.type != Value::OBJ)
            return errorResponse(400, "INVALID_REQUEST",
                                 "each post must be a JSON object");
        PostSpec ps;
        ps.id = strField(po, {"id", "name", "label"},
                         "P" + std::to_string(k + 1));
        ps.i = static_cast<int>(numField(
            po, {"i", "ix", "x_index", "grid_i", "row"}, -1.0));
        ps.j = static_cast<int>(numField(
            po, {"j", "iy", "y_index", "grid_j", "col"}, -1.0));
        ps.x_m = numField(po, {"x_m", "x", "x_coord_m"},
                          std::nan(""));
        ps.y_m = numField(po, {"y_m", "y", "y_coord_m"},
                          std::nan(""));
        ps.allowable_m = numField(
            po, {"allowable_deflection_m", "allowable_deflection",
                 "allowable", "delta_m", "delta",
                 "max_deflection_m", "deflection_limit_m"},
            std::nan(""));
        if (!std::isfinite(ps.allowable_m))
            return errorResponse(400, "MISSING_FIELD",
                                 "post '" + ps.id +
                                 "' requires allowable_deflection_m (0..0.08)");
        sr.posts.push_back(std::move(ps));
    }

    SolveResult res;
    try {
        res = solve(sr);
    } catch (const std::exception& e) {
        return errorResponse(500, "SOLVER_EXCEPTION", e.what());
    }
    if (!res.ok)
        return errorResponse(400, "SOLVER_INPUT_REJECTED", res.error);

    // ---- serialize success -------------------------------------------------
    Value root;
    root.type = Value::OBJ;
    root.object.emplace_back("ok", Value(true));
    root.object.emplace_back("model",
                             Value(std::string("five-point-small-deflection-membrane")));
    root.object.emplace_back("version", Value(std::string(version())));
    root.object.emplace_back("pressure_pa", Value(res.pressure_pa));
    root.object.emplace_back("tension_n_per_m",
                             Value(res.tension_n_per_m));

    Value grid;
    grid.type = Value::OBJ;
    grid.object.emplace_back("n_interior", Value(res.grid_n));
    grid.object.emplace_back("spacing_m", Value(res.spacing_m));
    grid.object.emplace_back("side_m", Value(res.side_m));
    grid.object.emplace_back("boundary_deflection_m", Value(0.0));
    root.object.emplace_back("grid", std::move(grid));

    root.object.emplace_back("max_deflection_m",
                             Value(res.max_deflection_m));
    // Short alias for clients that expect a bare numeric field.
    root.object.emplace_back("max_deflection",
                             Value(res.max_deflection_m));
    Value mx;
    mx.type = Value::OBJ;
    mx.object.emplace_back("i", Value(res.max_i));
    mx.object.emplace_back("j", Value(res.max_j));
    mx.object.emplace_back("x_m", Value(res.max_x_m));
    mx.object.emplace_back("y_m", Value(res.max_y_m));
    mx.object.emplace_back("value_m", Value(res.max_deflection_m));
    root.object.emplace_back("max_deflection_location", std::move(mx));

    // Node coordinate axes.
    Value xs(Value::ARR), ys(Value::ARR);
    xs.array.reserve(res.grid_n);
    ys.array.reserve(res.grid_n);
    for (int k = 1; k <= res.grid_n; ++k) {
        xs.array.emplace_back(Value(k * res.spacing_m));
        ys.array.emplace_back(Value(k * res.spacing_m));
    }
    root.object.emplace_back("x_nodes_m", std::move(xs));
    root.object.emplace_back("y_nodes_m", std::move(ys));

    if (sr.include_field) {
        Value field(Value::ARR);
        field.array.reserve(res.grid_n);
        for (int i = 0; i < res.grid_n; ++i) {
            Value row(Value::ARR);
            row.array.reserve(res.grid_n);
            for (int j = 0; j < res.grid_n; ++j)
                row.array.emplace_back(Value(res.field[i * res.grid_n + j]));
            field.array.emplace_back(std::move(row));
        }
        root.object.emplace_back("deflection_field_m", std::move(field));
        root.object.emplace_back(
            "field_ordering",
            Value(std::string("deflection_field_m[i0][j0] = w((i0+1)*h, "
                              "(j0+1)*h), downward positive, metres")));
    }

    Value postsJson(Value::ARR);
    Value reactionsMap;
    reactionsMap.type = Value::OBJ;
    Value contactIds(Value::ARR), detachedIds(Value::ARR);
    for (const PostResult& pr : res.posts) {
        postsJson.array.emplace_back(postToJson(pr));
        reactionsMap.object.emplace_back(pr.id, Value(pr.reaction_n));
        if (pr.contact) contactIds.array.emplace_back(Value(pr.id));
        else detachedIds.array.emplace_back(Value(pr.id));
    }
    root.object.emplace_back("posts", std::move(postsJson));
    root.object.emplace_back("reactions_n", reactionsMap);
    // Convenience alias: {post_id: reaction_newton}.
    root.object.emplace_back("reactions", reactionsMap);
    root.object.emplace_back("contact_post_ids", std::move(contactIds));
    root.object.emplace_back("detached_post_ids", std::move(detachedIds));

    Value eq;
    eq.type = Value::OBJ;
    eq.object.emplace_back("pressure_resultant_n",
                           Value(res.pressure_resultant_n));
    eq.object.emplace_back("sum_post_reactions_n",
                           Value(res.sum_post_reactions_n));
    eq.object.emplace_back("boundary_edge_reactions_n",
                           Value(res.boundary_reaction_n));
    root.object.emplace_back("equilibrium_n", std::move(eq));

    Value solver;
    solver.type = Value::OBJ;
    solver.object.emplace_back("method",
        Value(std::string("matrix-free CG + exhaustive active-set enumeration")));
    solver.object.emplace_back("cg_tolerance", Value(sr.cg_tolerance));
    solver.object.emplace_back("cg_solves", Value(res.cg_solves));
    solver.object.emplace_back("cg_iterations_total",
                               Value(res.cg_iterations_total));
    solver.object.emplace_back("cg_max_relative_residual",
                               Value(res.final_relative_residual));
    solver.object.emplace_back("peak_rss_kb", Value(res.peak_rss_kb));
    solver.object.emplace_back("rss_limit_mib", Value(24.0));
    root.object.emplace_back("solver_diagnostics", std::move(solver));

    return {200, json::dump(root)};
}

}  // namespace membrane
