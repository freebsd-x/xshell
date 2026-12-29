#pragma once
// Arithmetic typed into the search: "2+2", "20% of 80" it leaves alone, "5 km in miles".
// The sums are the Calculator's own.

#include "../../../apps/Calculator.xapp/src/maths.h"
#include "shell_find.h"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sum {

struct Result { std::string shown, value; };       // "5 km = 3.1 mi", and what's copied

// Other names the units go by than those the Calculator shows.
inline bool named(const maths::Unit& u, std::string_view want) {
    const std::string name = find::folded(u.name), symbol = find::folded(u.symbol);
    const std::string_view plain = std::string_view(name).substr(0, name.find(" ("));     // "cups (us)"
    if (want == symbol || want == plain) return true;
    if (plain.ends_with('s') && want == plain.substr(0, plain.size() - 1)) return true;
    struct Also { const char* symbol; const char* names[4]; };
    static constexpr Also kAlso[] = {
        {"m", {"meter", "meters"}}, {"cm", {"centimeter", "centimeters"}}, {"mm", {"millimeter", "millimeters"}}, {"km", {"kilometer", "kilometers"}},
        {"in", {"inch", "\""}}, {"ft", {"foot", "'"}}, {"°c", {"c", "centigrade"}}, {"°f", {"f"}}, {"kg", {"kilo", "kilos"}}, {"lb", {"lbs"}}, {"t", {"ton", "tons"}},
        {"l", {"liter", "liters"}}, {"ml", {"milliliter", "milliliters"}}, {"m²", {"m2", "square meters"}}, {"cm²", {"cm2"}}, {"km²", {"km2", "square kilometers"}},
        {"ft²", {"ft2", "sqft"}}, {"m³", {"m3", "cubic meters"}}, {"km/h", {"kmh", "kph"}}, {"gal", {"gallon", "gallons"}}, {"cup", {"cups"}},
        {"tbsp", {"tablespoon"}}, {"tsp", {"teaspoon"}}, {"fl oz", {"floz"}}, {"pt", {"pint"}}, {"st", {"stone"}}, {"근", {"geun"}}, {"돈", {"don"}},
        {"mph", {"miles per hour"}}, {"kn", {"knot"}}};
    for (const Also& a : kAlso)
        if (symbol == a.symbol) for (const char* n : a.names) if (n && want == n) return true;
    return false;
}

inline std::string_view trimmed(std::string_view s) {
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}

inline std::optional<Result> units(const std::string& typed) {
    const std::string low = find::folded(typed);
    for (const std::string_view between : {" in ", " to ", " as ", " into "}) {
        const size_t at = low.rfind(between);
        if (at == low.npos) continue;
        const std::string_view left = trimmed(std::string_view(low).substr(0, at)), right = trimmed(std::string_view(low).substr(at + between.size()));
        for (const maths::Kind& k : maths::kinds()) {
            const maths::Unit* to = nullptr;
            for (const maths::Unit& u : k.units) if (named(u, right)) { to = &u; break; }
            if (!to) continue;
            // The unit on the left is as much of its end as is one: "10 fl oz", "5km".
            for (size_t i = 1; i < left.size(); ++i) {
                if ((static_cast<unsigned char>(left[i]) & 0xC0) == 0x80) continue;
                const std::string_view unit = trimmed(left.substr(i));
                for (const maths::Unit& from : k.units) {
                    if (!named(from, unit)) continue;
                    const auto n = maths::evaluate(std::string(trimmed(left.substr(0, i))));
                    if (!n.error.empty() || n.unfinished) continue;
                    const std::string value = maths::shown(maths::convert(from, *to, n.value));
                    return Result{maths::shown(n.value) + " " + from.symbol + " = " + value + " " + to->symbol, value};
                }
            }
        }
    }
    return std::nullopt;
}

// A day or a telephone number: "2026-12-16", "2026/12/16", "16/12/2026", "02-123-4567",
// "+82-10-1234-5678". (But "10-3-2" is a sum.)
inline bool dayOrNumber(std::string_view t) {
    const bool abroad = t.starts_with('+');
    if (abroad) t.remove_prefix(1);
    const size_t at = t.find_first_not_of("0123456789");
    if (at == t.npos || (t[at] != '-' && t[at] != '/')) return false;
    const char between = t[at];
    std::vector<std::string_view> parts;
    for (;;) {
        const size_t end = t.find(between);
        parts.push_back(t.substr(0, end));
        if (parts.back().empty() || parts.back().find_first_not_of("0123456789") != t.npos) return false;
        if (end == t.npos) break;
        t.remove_prefix(end + 1);
    }
    if (parts.size() < 3) return false;
    const auto year = [](std::string_view p) { return p.size() == 4 && (p.starts_with("19") || p.starts_with("20")); };
    if (parts.size() == 3 && parts[1].size() <= 2 && ((year(parts[0]) && parts[2].size() <= 2) || (year(parts[2]) && parts[0].size() <= 2))) return true;
    return between == '-' && (abroad || parts[0].starts_with('0') || (parts.back().size() == 4 && parts[parts.size() - 2].size() >= 3));
}

// Nothing for what's no sum, or only a number: "2026", "report-3", "2+".
inline std::optional<Result> of(const std::string& typed) {
    if (typed.size() > 200) return std::nullopt;
    if (auto u = units(typed)) return u;
    std::string t(trimmed(typed));
    const bool digit = t.find_first_of("0123456789") != t.npos;
    if (!digit || t.find_first_of("+-*/^%!(") == t.npos) {
        bool sign = false;
        for (const char* s : {"×", "÷", "−", "√", "²", "π"}) sign = sign || t.find(s) != t.npos;
        if (!sign || (!digit && t.find("π") == t.npos)) return std::nullopt;
    }
    if (dayOrNumber(t)) return std::nullopt;
    const auto a = maths::evaluate(t);
    if (!a.error.empty() || a.unfinished) return std::nullopt;
    const std::string v = maths::shown(a.value);
    if (v == t) return std::nullopt;                   // ("-5")
    return Result{t + " = " + v, v};
}

}  // namespace sum
