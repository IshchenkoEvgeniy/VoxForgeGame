#include "model/recipe.h"

#include "core/json.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <optional>
#include <toml++/toml.hpp>
#include <yyjson.h>

namespace vf::model {
namespace {

constexpr usize kMaxRecipeJson = 64u << 20;

struct Value {
    enum class Kind : u8 { Number, Bool, String } kind = Kind::Number;
    f64 num = 0;
    bool is_int = true; // a number written as an integer (TOML integer, integral override)
    bool b = false;
    std::string s;
};

bool is_ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool is_ident(char c) {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}
bool is_identifier(std::string_view s) {
    if (s.empty() || !is_ident_start(s[0])) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), is_ident);
}

bool integral(f64 v) {
    return std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 9007199254740992.0;
}

// A float as JSON with a decimal point or exponent (std::format gives "2" for 2.0).
std::string float_text(f64 v) {
    std::string s = std::format("{}", v);
    if (s.find_first_of(".eEn") == std::string::npos) {
        s += ".0";
    }
    return s;
}

std::string number_text(f64 v) {
    if (integral(v)) {
        return std::format("{}", static_cast<i64>(v));
    }
    return std::format("{}", v);
}

using Scope = std::map<std::string, Value, std::less<>>;

// Recursive-descent arithmetic over parameters. Doubles only: identical results on every machine
// for + - * / and sqrt (IEEE 754); no trigonometry.
class Expr {
  public:
    Expr(std::string_view src, const Scope& scope) : m_s(src), m_scope(scope) {}

    bool eval(f64* out, std::string* error) {
        *out = sum();
        skip();
        if (m_err.empty() && m_p != m_s.size()) {
            m_err = std::format("unexpected '{}' at position {}", m_s.substr(m_p, 1), m_p + 1);
        }
        if (m_err.empty() && !std::isfinite(*out)) {
            m_err = "the result is not a finite number";
        }
        if (!m_err.empty()) {
            *error = std::format("in \"{}\": {}", m_s, m_err);
            return false;
        }
        return true;
    }

  private:
    void skip() {
        while (m_p < m_s.size() && (m_s[m_p] == ' ' || m_s[m_p] == '\t')) {
            ++m_p;
        }
    }
    bool eat(std::string_view tok) {
        skip();
        if (m_s.substr(m_p, tok.size()) == tok) {
            m_p += tok.size();
            return true;
        }
        return false;
    }
    f64 fail(std::string msg) {
        if (m_err.empty()) {
            m_err = std::move(msg);
        }
        m_p = m_s.size();
        return 0;
    }
    f64 sum() {
        f64 v = product();
        while (m_err.empty()) {
            if (eat("+")) {
                v += product();
            } else if (eat("-")) {
                v -= product();
            } else {
                break;
            }
        }
        return v;
    }
    f64 product() {
        f64 v = unary();
        while (m_err.empty()) {
            if (eat("//")) {
                const f64 r = unary();
                v = r == 0 ? fail("division by zero") : std::floor(v / r);
            } else if (eat("*")) {
                v *= unary();
            } else if (eat("/")) {
                const f64 r = unary();
                v = r == 0 ? fail("division by zero") : v / r;
            } else if (eat("%")) {
                const f64 r = unary();
                v = r == 0 ? fail("division by zero") : v - r * std::floor(v / r); // sign of the divisor
            } else {
                break;
            }
        }
        return v;
    }
    f64 unary() {
        if (eat("-")) {
            return -unary();
        }
        if (eat("+")) {
            return unary();
        }
        return primary();
    }
    f64 primary() {
        skip();
        if (m_p >= m_s.size()) {
            return fail("unexpected end of expression");
        }
        if (eat("(")) {
            const f64 v = sum();
            return eat(")") ? v : fail("missing ')'");
        }
        const char c = m_s[m_p];
        if ((c >= '0' && c <= '9') || c == '.') {
            const usize start = m_p;
            while (m_p < m_s.size() &&
                   ((m_s[m_p] >= '0' && m_s[m_p] <= '9') || m_s[m_p] == '.' || m_s[m_p] == 'e' ||
                    m_s[m_p] == 'E' ||
                    ((m_s[m_p] == '-' || m_s[m_p] == '+') && (m_s[m_p - 1] == 'e' || m_s[m_p - 1] == 'E')))) {
                ++m_p;
            }
            const std::string num(m_s.substr(start, m_p - start));
            char* end = nullptr;
            const f64 v = std::strtod(num.c_str(), &end);
            return end == num.c_str() + num.size() ? v : fail(std::format("bad number '{}'", num));
        }
        if (!is_ident_start(c)) {
            return fail(std::format("unexpected '{}'", c));
        }
        const usize start = m_p;
        while (m_p < m_s.size() && is_ident(m_s[m_p])) {
            ++m_p;
        }
        const std::string_view name = m_s.substr(start, m_p - start);
        if (eat("(")) {
            std::vector<f64> args;
            if (!eat(")")) {
                do {
                    args.push_back(sum());
                } while (m_err.empty() && eat(","));
                if (!eat(")")) {
                    return fail(std::format("missing ')' after the arguments of {}", name));
                }
            }
            return call(name, args);
        }
        const auto it = m_scope.find(name);
        if (it == m_scope.end()) {
            std::string known;
            for (const auto& [k, v] : m_scope) {
                known += known.empty() ? k : ", " + k;
            }
            return fail(std::format("unknown name '{}' (known: {})", name, known.empty() ? "none" : known));
        }
        if (it->second.kind == Value::Kind::String) {
            return fail(std::format("'{}' is a string, not a number", name));
        }
        return it->second.kind == Value::Kind::Bool ? (it->second.b ? 1.0 : 0.0) : it->second.num;
    }
    f64 call(std::string_view f, const std::vector<f64>& a) {
        auto need = [&](usize n) {
            if (a.size() != n) {
                fail(std::format("{}() takes {} argument{}", f, n, n == 1 ? "" : "s"));
                return false;
            }
            return true;
        };
        if (f == "min" || f == "max") {
            if (a.empty()) {
                return fail(std::format("{}() needs at least one argument", f));
            }
            return f == "min" ? *std::min_element(a.begin(), a.end()) : *std::max_element(a.begin(), a.end());
        }
        if (f == "abs" && need(1)) {
            return std::fabs(a[0]);
        }
        if (f == "floor" && need(1)) {
            return std::floor(a[0]);
        }
        if (f == "ceil" && need(1)) {
            return std::ceil(a[0]);
        }
        if (f == "round" && need(1)) {
            return std::round(a[0]); // half away from zero
        }
        if (f == "sqrt" && need(1)) {
            return a[0] < 0 ? fail("sqrt of a negative number") : std::sqrt(a[0]);
        }
        return m_err.empty()
                   ? fail(std::format("unknown function '{}' (min, max, abs, floor, ceil, round, sqrt)", f))
                   : 0;
    }

    std::string_view m_s;
    const Scope& m_scope;
    usize m_p = 0;
    std::string m_err;
};

class Expander {
  public:
    Expander(std::string_view source, std::string* error) : m_source(source), m_error(error) {}

    bool fail(const toml::node* n, const std::string& msg) {
        *m_error = n ? std::format("{}:{}: {}", m_source, n->source().begin.line, msg)
                     : std::format("{}: {}", m_source, msg);
        return false;
    }

    // "{expr}" interpolation; "$name" and "=expr" are handled by the caller.
    bool interpolate(const toml::node* n, std::string_view s, const Scope& scope, std::string* out) {
        out->clear();
        for (usize i = 0; i < s.size(); ++i) {
            if (s[i] == '{' && i + 1 < s.size() && s[i + 1] == '{') {
                *out += '{';
                ++i;
            } else if (s[i] == '}' && i + 1 < s.size() && s[i + 1] == '}') {
                *out += '}';
                ++i;
            } else if (s[i] == '{') {
                const usize close = s.find('}', i);
                if (close == std::string_view::npos) {
                    return fail(n,
                                std::format("unclosed '{{' in \"{}\" (write {{{{ for a literal brace)", s));
                }
                const std::string_view inner = s.substr(i + 1, close - i - 1);
                const auto it = scope.find(inner);
                if (it != scope.end() && it->second.kind == Value::Kind::String) {
                    *out += it->second.s;
                } else {
                    f64 v = 0;
                    std::string err;
                    if (!Expr(inner, scope).eval(&v, &err)) {
                        return fail(n, err);
                    }
                    *out += number_text(v);
                }
                i = close;
            } else if (s[i] == '}') {
                return fail(n, std::format("unmatched '}}' in \"{}\" (write }}}} for a literal brace)", s));
            } else {
                *out += s[i];
            }
        }
        return true;
    }

    bool value(const toml::node& n, const Scope& scope, JsonWriter& w) {
        if (const toml::table* t = n.as_table()) {
            w.begin_object();
            for (auto&& [k, v] : *t) {
                w.key(k.str());
                if (!value(v, scope, w)) {
                    return false;
                }
            }
            w.end_object();
            return true;
        }
        if (const toml::array* a = n.as_array()) {
            w.begin_array();
            for (const toml::node& v : *a) {
                if (!value(v, scope, w)) {
                    return false;
                }
            }
            w.end_array();
            return true;
        }
        if (n.is_integer()) {
            w.i64(n.as_integer()->get());
            return true;
        }
        if (n.is_floating_point()) {
            const f64 v = n.as_floating_point()->get();
            if (!std::isfinite(v)) {
                return fail(&n, "inf and nan are not allowed");
            }
            w.raw(float_text(v)); // keeps the type: 2.0 stays a float
            return true;
        }
        if (n.is_boolean()) {
            w.boolean(n.as_boolean()->get());
            return true;
        }
        if (!n.is_string()) {
            return fail(&n, "dates and times are not allowed in recipes");
        }
        const std::string_view s = n.as_string()->get();
        if (s.size() > 1 && s[0] == '$' && is_identifier(s.substr(1))) {
            const auto it = scope.find(s.substr(1));
            if (it == scope.end()) {
                return fail(&n, std::format("unknown parameter '{}': add it to [params]", s.substr(1)));
            }
            write(it->second, w);
            return true;
        }
        if (s.size() > 1 && s[0] == '=') {
            f64 v = 0;
            std::string err;
            if (!Expr(s.substr(1), scope).eval(&v, &err)) {
                return fail(&n, err);
            }
            integral(v) ? w.i64(static_cast<i64>(v)) : w.f64(v);
            return true;
        }
        std::string text;
        if (!interpolate(&n, s, scope, &text)) {
            return false;
        }
        w.string(text);
        return true;
    }

    static void write(const Value& v, JsonWriter& w) {
        switch (v.kind) {
        case Value::Kind::Bool:
            w.boolean(v.b);
            break;
        case Value::Kind::String:
            w.string(v.s);
            break;
        case Value::Kind::Number:
            v.is_int&& integral(v.num) ? w.i64(static_cast<i64>(v.num)) : w.raw(float_text(v.num));
            break;
        }
    }

  private:
    std::string_view m_source;
    std::string* m_error;
};

bool check_keys(Expander& x, const toml::table& t, std::initializer_list<std::string_view> allowed,
                std::string_view where) {
    for (auto&& [k, v] : t) {
        if (std::find(allowed.begin(), allowed.end(), k.str()) == allowed.end()) {
            std::string list;
            for (const std::string_view a : allowed) {
                list += list.empty() ? std::string(a) : ", " + std::string(a);
            }
            return x.fail(&v, std::format("unknown key '{}' in {} (allowed: {})", k.str(), where, list));
        }
    }
    return true;
}

// TOML basic string.
std::string quote(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            if (static_cast<u8>(c) < 0x20) {
                out += std::format("\\u{:04x}", static_cast<u8>(c));
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

std::string toml_key(std::string_view k) {
    const bool bare =
        !k.empty() && std::all_of(k.begin(), k.end(), [](char c) { return is_ident(c) || c == '-'; });
    return bare ? std::string(k) : quote(k);
}

// JSON value -> TOML inline value. Recipe strings are escaped so that "$", "=" and "{" stay literal.
void toml_value(yyjson_val* v, std::string& out) {
    if (yyjson_is_obj(v)) {
        out += "{";
        usize i = 0, n = 0;
        yyjson_val *k = nullptr, *val = nullptr;
        bool first = true;
        yyjson_obj_foreach(v, i, n, k, val) {
            if (yyjson_is_null(val)) {
                continue;
            }
            out += first ? " " : ", ";
            first = false;
            out += toml_key(std::string_view(yyjson_get_str(k), yyjson_get_len(k)));
            out += " = ";
            toml_value(val, out);
        }
        out += first ? "}" : " }";
    } else if (yyjson_is_arr(v)) {
        out += "[";
        usize i = 0, n = 0;
        yyjson_val* e = nullptr;
        yyjson_arr_foreach(v, i, n, e) {
            out += i == 0 ? "" : ", ";
            toml_value(e, out);
        }
        out += "]";
    } else if (yyjson_is_str(v)) {
        const std::string_view s(yyjson_get_str(v), yyjson_get_len(v));
        std::string esc;
        const bool special = !s.empty() && (s[0] == '$' || s[0] == '=');
        for (const char c : s) {
            esc += c;
            if (c == '{' || c == '}') {
                esc += c;
            }
        }
        // A literal "$x" / "=x" would read back as a parameter or an expression: its first
        // character is written through interpolation ({dollar}, {equals}).
        if (special) {
            out += quote(std::string(s[0] == '$' ? "{dollar}" : "{equals}") + esc.substr(1));
        } else {
            out += quote(esc);
        }
    } else if (yyjson_is_bool(v)) {
        out += yyjson_get_bool(v) ? "true" : "false";
    } else if (yyjson_is_int(v)) {
        out +=
            yyjson_is_sint(v) ? std::format("{}", yyjson_get_sint(v)) : std::format("{}", yyjson_get_uint(v));
    } else if (yyjson_is_real(v)) {
        std::string s = std::format("{}", yyjson_get_real(v));
        if (s.find_first_of(".eE") == std::string::npos) {
            s += ".0";
        }
        out += s;
    } else {
        out += "\"\"";
    }
}

} // namespace

bool recipe_expand(std::string_view text, std::string_view source, yyjson_val* overrides, Recipe* out,
                   std::string* error) {
    toml::parse_result parsed = toml::parse(text, source);
    if (!parsed) {
        const toml::parse_error& e = parsed.error();
        *error = std::format("{}:{}: TOML syntax error: {}", source, e.source().begin.line, e.description());
        return false;
    }
    const toml::table& root = parsed.table();
    Expander x(source, error);
    if (!check_keys(x, root, {"description", "model", "params", "step"}, "the recipe")) {
        return false;
    }
    Recipe r;
    if (const toml::node* n = root.get("description")) {
        if (!n->is_string()) {
            return x.fail(n, "'description' must be a string");
        }
        r.description = std::string(n->as_string()->get());
    }
    if (const toml::node* n = root.get("model")) {
        const toml::table* t = n->as_table();
        if (!t) {
            return x.fail(n, "[model] must be a table: name, voxel_size, palette");
        }
        if (!check_keys(x, *t, {"name", "voxel_size", "palette"}, "[model]")) {
            return false;
        }
        if (const toml::node* v = t->get("name")) {
            if (!v->is_string() || v->as_string()->get().empty()) {
                return x.fail(v, "'name' must be a non-empty string");
            }
            r.name = std::string(v->as_string()->get());
        }
        if (const toml::node* v = t->get("voxel_size")) {
            const std::optional<f64> d = v->value<f64>();
            if (!d || *d < 1e-4 || *d > 1e4) {
                return x.fail(v, "'voxel_size' must be a number in 0.0001..10000 (metres per voxel)");
            }
            r.voxel_size = static_cast<f32>(*d);
        }
        if (const toml::node* v = t->get("palette")) {
            if (!v->is_string() || (v->as_string()->get() != "default" && v->as_string()->get() != "empty")) {
                return x.fail(v, "'palette' must be \"default\" (32 named colours) or \"empty\"");
            }
            r.palette = std::string(v->as_string()->get());
        }
    }

    Scope params;
    if (const toml::node* n = root.get("params")) {
        const toml::table* t = n->as_table();
        if (!t) {
            return x.fail(n, "[params] must be a table of name = value");
        }
        for (auto&& [k, v] : *t) {
            if (!is_identifier(k.str()) || k.str() == "i") {
                return x.fail(&v,
                              std::format("parameter name '{}' must be an identifier (letters, digits, _) "
                                          "and not 'i' (the repeat index)",
                                          k.str()));
            }
            Value val;
            if (v.is_integer()) {
                val.num = static_cast<f64>(v.as_integer()->get());
            } else if (v.is_floating_point()) {
                val.num = v.as_floating_point()->get();
                val.is_int = false;
            } else if (v.is_boolean()) {
                val.kind = Value::Kind::Bool;
                val.b = v.as_boolean()->get();
            } else if (v.is_string()) {
                val.kind = Value::Kind::String;
                val.s = std::string(v.as_string()->get());
            } else {
                return x.fail(&v, std::format("parameter '{}' must be a number, boolean or string", k.str()));
            }
            params.emplace(std::string(k.str()), std::move(val));
        }
    }
    if (overrides && !yyjson_is_null(overrides)) {
        if (!yyjson_is_obj(overrides)) {
            *error = "'params' must be an object of name: value";
            return false;
        }
        usize i = 0, n = 0;
        yyjson_val *k = nullptr, *v = nullptr;
        yyjson_obj_foreach(overrides, i, n, k, v) {
            const std::string_view name(yyjson_get_str(k), yyjson_get_len(k));
            const auto it = params.find(name);
            if (it == params.end()) {
                std::string known;
                for (const auto& [pk, pv] : params) {
                    known += known.empty() ? pk : ", " + pk;
                }
                *error = std::format("the recipe has no parameter '{}' (it has: {})", name,
                                     known.empty() ? "none" : known);
                return false;
            }
            Value& dst = it->second;
            if (dst.kind == Value::Kind::Number && yyjson_is_num(v)) {
                dst.num = yyjson_get_num(v);
                dst.is_int = !yyjson_is_real(v) || integral(dst.num);
                if (!std::isfinite(dst.num)) {
                    *error = std::format("parameter '{}' must be a finite number", name);
                    return false;
                }
            } else if (dst.kind == Value::Kind::Bool && yyjson_is_bool(v)) {
                dst.b = yyjson_get_bool(v);
            } else if (dst.kind == Value::Kind::String && yyjson_is_str(v)) {
                dst.s = std::string(yyjson_get_str(v), yyjson_get_len(v));
            } else {
                *error = std::format("parameter '{}' must be a {}", name,
                                     dst.kind == Value::Kind::Number ? "number"
                                     : dst.kind == Value::Kind::Bool ? "boolean"
                                                                     : "string");
                return false;
            }
        }
    }
    // Literal "$" / "=" at the start of a recorded string (recipe_to_toml writes "{dollar}x").
    params.emplace("dollar", Value{Value::Kind::String, 0, false, false, "$"});
    params.emplace("equals", Value{Value::Kind::String, 0, false, false, "="});

    const toml::node* steps_node = root.get("step");
    const toml::array* steps = steps_node ? steps_node->as_array() : nullptr;
    if (!steps || steps->empty()) {
        return x.fail(steps_node, "the recipe needs at least one [[step]] with cmd = \"model.…\"");
    }
    usize json_bytes = 0;
    for (const toml::node& sn : *steps) {
        const toml::table* st = sn.as_table();
        if (!st) {
            return x.fail(&sn, "each step must be a [[step]] table");
        }
        if (!check_keys(x, *st, {"cmd", "args", "repeat"}, "a step")) {
            return false;
        }
        const toml::node* cmd = st->get("cmd");
        if (!cmd || !cmd->is_string()) {
            return x.fail(st, "a step needs cmd = \"model.…\"");
        }
        const toml::node* args = st->get("args");
        if (args && !args->is_table()) {
            return x.fail(args, "'args' must be a table, e.g. args = { min = [0, 0, 0], max = [3, 3, 3] }");
        }
        if (args && args->as_table()->contains("model")) {
            return x.fail(args, "a recipe builds its own model: remove 'model' from args");
        }
        i64 count = 1;
        bool repeated = false;
        if (const toml::node* rn = st->get("repeat")) {
            repeated = true;
            if (rn->is_integer()) {
                count = rn->as_integer()->get();
            } else if (rn->is_string() && rn->as_string()->get().starts_with("=")) {
                f64 v = 0;
                std::string err;
                if (!Expr(rn->as_string()->get().substr(1), params).eval(&v, &err)) {
                    return x.fail(rn, err);
                }
                if (!integral(v)) {
                    return x.fail(rn, std::format("'repeat' evaluates to {}, not an integer", v));
                }
                count = static_cast<i64>(v);
            } else {
                return x.fail(rn, "'repeat' must be an integer or \"=expression\"");
            }
            if (count < 0 || count > kMaxRepeat) {
                return x.fail(rn, std::format("'repeat' is {}, it must be in 0..{}", count, kMaxRepeat));
            }
        }
        Scope scope = params;
        for (i64 i = 0; i < count; ++i) {
            if (repeated) {
                scope["i"] = Value{Value::Kind::Number, static_cast<f64>(i), true, false, {}};
            }
            JsonWriter w;
            if (args) {
                if (!x.value(*args, scope, w)) {
                    return false;
                }
            } else {
                w.begin_object();
                w.end_object();
            }
            if (r.steps.size() >= kMaxRecipeSteps) {
                return x.fail(&sn, std::format("the recipe expands to more than {} steps", kMaxRecipeSteps));
            }
            json_bytes += w.str().size();
            if (json_bytes > kMaxRecipeJson) {
                return x.fail(&sn, "the expanded recipe is larger than 64 MB");
            }
            r.steps.push_back({std::string(cmd->as_string()->get()), w.take(), sn.source().begin.line});
        }
    }
    *out = std::move(r);
    return true;
}

bool recipe_eval(std::string_view expr, const std::map<std::string, f64, std::less<>>& vars, f64* out,
                 std::string* error) {
    Scope scope;
    for (const auto& [name, v] : vars) {
        scope[name].num = v;
    }
    return Expr(expr, scope).eval(out, error);
}

std::string recipe_to_toml(const Recipe& r) {
    std::string s;
    s += "# VoxForge model recipe (docs/architecture/11-voxel-editor.md): model.recipe.run replays it.\n";
    if (!r.description.empty()) {
        s += "description = " + quote(r.description) + "\n";
    }
    s += "\n[model]\n";
    s += "name = " + quote(r.name) + "\n";
    std::string vs = std::format("{}", r.voxel_size);
    if (vs.find_first_of(".eE") == std::string::npos) {
        vs += ".0";
    }
    s += "voxel_size = " + vs + "\n";
    s += "palette = " + quote(r.palette) + "\n";
    for (const RecipeStep& st : r.steps) {
        s += "\n[[step]]\n";
        s += "cmd = " + quote(st.cmd) + "\n";
        yyjson_doc* doc = yyjson_read(st.args.data(), st.args.size(), 0);
        yyjson_val* root = doc ? yyjson_doc_get_root(doc) : nullptr;
        if (root && yyjson_is_obj(root) && yyjson_obj_size(root) > 0) {
            s += "args = ";
            toml_value(root, s);
            s += "\n";
        }
        yyjson_doc_free(doc);
    }
    return s;
}

} // namespace vf::model
