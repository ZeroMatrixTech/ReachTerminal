#include "investment.hpp"

namespace reach {
namespace {
struct Term {
    long double t, cash;
};
using Terms = std::vector<Term>;

// x = log(1+r). Scale the exponential sum by a positive factor to prevent
// overflow near -100%, retaining its sign and a relative cancellation check.
struct Value {
    long double sum = 0, absolute = 0;
    bool zero() const {
        return std::abs(sum) <= 64 * std::numeric_limits<long double>::epsilon() * absolute;
    }
};
Value evaluate(const Terms &terms, long double x) {
    auto offset = x < 0 ? terms.back().t : terms.front().t;
    Value value;
    for (auto [t, c] : terms) {
        auto v = c * std::exp((offset - t) * x);
        value.sum += v;
        value.absolute += std::abs(v);
    }
    return value;
}
int changes(const Terms &terms) {
    int n = 0;
    for (size_t i = 1; i < terms.size(); ++i)
        n += (terms[i - 1].cash > 0) != (terms[i].cash > 0);
    return n;
}
// All roots, including tangent roots. Multiplying the NPV by exp(pivot*x)
// preserves its zeros. Differentiating this product gives coefficients
// (pivot-t)*cash, with one fewer sign change when pivot ends the first
// sign block. Its roots partition the original sum into monotone intervals
// after scaling. This avoids dependence on a starting guess or scan grid.
std::vector<long double> roots(const Terms &terms, long double lo, long double hi,
                               bool &ill_conditioned) {
    std::vector<long double> cuts{lo}, found;
    if (changes(terms) > 1) {
        size_t k = 1;
        while ((terms[k].cash > 0) == (terms[0].cash > 0))
            ++k;
        auto pivot = terms[k - 1].t;
        Terms derivative;
        long double peak = 0;
        for (auto [t, c] : terms)
            if (t != pivot) {
                auto v = (pivot - t) * c;
                peak = std::max(peak, std::abs(v));
                derivative.push_back({t, v});
            }
        for (auto &v : derivative)
            v.cash /= peak;
        bool critical_tangent = false;
        auto critical = roots(derivative, lo, hi, critical_tangent);
        for (auto x : critical)
            if (x > lo && x < hi)
                cuts.push_back(x);
    }
    cuts.push_back(hi);
    auto left = evaluate(terms, lo);
    for (size_t i = 1; i < cuts.size(); ++i) {
        auto a = cuts[i - 1], b = cuts[i];
        auto right = evaluate(terms, b);
        if (right.zero()) {
            found.push_back(b);
            ill_conditioned = true;
        } else if (!left.zero() && (left.sum > 0) != (right.sum > 0)) {
            for (int j = 0; j < 160; ++j) {
                auto m = (a + b) / 2;
                if (m == a || m == b)
                    break;
                auto v = evaluate(terms, m);
                if (v.sum == 0) {
                    a = b = m;
                    break;
                }
                if ((v.sum > 0) == (left.sum > 0))
                    a = m;
                else
                    b = m;
            }
            found.push_back((a + b) / 2);
        }
        left = right;
    }
    return found;
}
} // namespace
json xirr(const DatedFlows &payments) {
    json result = {
        {"annualized", nullptr}, {"issue", nullptr}, {"residual_usd", nullptr}, {"roots", 0}};
    auto stop = [&](const char *why) {
        result["issue"] = why;
        return result;
    };
    Terms terms;
    long double absolute = 0;
    std::string first;
    for (const auto &[day, c] : payments) {
        date(day);
        require(std::isfinite(c), "Invalid investor cash flow");
        if (c == 0)
            continue;
        if (first.empty())
            first = day;
        terms.push_back({days(first, day) / 365.L, c});
        absolute += std::abs(c);
    }
    result["dates"] = terms.size();
    if (terms.size() < 2)
        return stop("insufficient_dates");
    int n = changes(terms);
    if (!n)
        return stop("one_sign");
    // Bound the work on unusually oscillatory or oversized inputs.
    if (n > 64 || static_cast<size_t>(n) * n * terms.size() > 2000000)
        return stop("complex_flows");
    // Beyond these bounds the first (last) discounted term exceeds all others combined.
    long double hi = 1 + std::log(absolute / std::abs(terms.front().cash)) / terms[1].t;
    long double lo = -1 - std::log(absolute / std::abs(terms.back().cash)) /
                              (terms.back().t - terms[terms.size() - 2].t);
    bool unstable = false;
    auto solutions = roots(terms, lo, hi, unstable);
    result["roots"] = solutions.size();
    if (solutions.size() > 1)
        return stop("multiple_roots");
    if (unstable)
        return stop("ill_conditioned");
    if (solutions.empty())
        return stop("no_root");
    auto rate = static_cast<double>(std::expm1(solutions.front()));
    if (!std::isfinite(rate) || rate <= -1 || !std::isfinite(rate * 100))
        return stop("out_of_range");
    auto x = std::log1p(static_cast<long double>(rate));
    auto v = evaluate(terms, x);
    auto residual = v.sum * std::exp(std::max(0.L, -x * terms.back().t));
    if (!std::isfinite(residual) || std::abs(residual) > .00001L ||
        std::abs(v.sum) > 1e-10L * v.absolute)
        return stop("ill_conditioned");
    result["residual_usd"] = residual;
    result["annualized"] = rate;
    return result;
}
} // namespace reach
