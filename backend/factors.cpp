#include "drivers.hpp"
#include <numeric>
namespace reach::drivers {
namespace {
using Vector = std::vector<Real>;
constexpr size_t columns = 7;
using Matrix = std::array<std::array<Real, columns>, columns>;
Real dot(const Vector &a, const Vector &b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.L);
}
} // namespace
// QR with reorthogonalization, on columns of unit length. Reject weak rank
// instead of silently removing a factor. Each row is an exact daily overlap.
json regression(const std::vector<Observation> &rows) {
    size_t n = rows.size();
    json out = {{"count", n}, {"issue", ""}, {"coefficients", json::array()}};
    if (n) {
        out["from"] = rows.front().date;
        out["to"] = rows.back().date;
    }
    auto unavailable = [&](std::string code) {
        out["issue"] = code;
        return out;
    };
    if (n < 30)
        return unavailable("short_sample");
    std::array<Vector, columns> q;
    Vector y;
    for (auto &row : rows) {
        y.push_back(row.r - row.factors[6]);
        for (size_t j = 0; j < columns; ++j)
            q[j].push_back(j ? row.factors[j - 1] : 1.L);
    }
    Real mean = std::accumulate(y.begin(), y.end(), 0.L) / n, ss = 0;
    for (auto v : y)
        ss += (v - mean) * (v - mean);
    if (ss <= 1.e-24L * n)
        return unavailable("flat_response");
    Matrix r{}, inv{};
    for (size_t j = 0; j < columns; ++j) {
        Real norm = std::sqrt(dot(q[j], q[j]));
        if (norm <= 1.e-14L)
            return unavailable("rank_deficient");
        for (auto &val : q[j])
            val /= norm;
        for (int pass = 0; pass < 2; ++pass)
            for (size_t k = 0; k < j; ++k) {
                Real a = dot(q[k], q[j]);
                r[k][j] += a * norm;
                for (size_t i = 0; i < n; ++i)
                    q[j][i] -= a * q[k][i];
            }
        Real diagonal = std::sqrt(dot(q[j], q[j]));
        if (diagonal < 1.e-8L)
            return unavailable("rank_deficient");
        r[j][j] = diagonal * norm;
        for (auto &v : q[j])
            v /= diagonal;
    }
    std::array<Real, columns> b{}, hc{}, linked{};
    for (size_t k = 0; k < columns; ++k) {
        for (size_t j = k + 1; j-- > 0;) {
            Real a = j == k ? 1 : 0;
            for (size_t l = j + 1; l <= k; ++l)
                a -= r[j][l] * inv[l][k];
            inv[j][k] = a / r[j][j];
        }
        auto proj = dot(q[k], y);
        for (size_t j = 0; j <= k; ++j)
            b[j] += inv[j][k] * proj;
    }
    Real growth = 1, residual = 0, rf = 0, rss = 0;
    for (size_t i = 0; i < n; ++i) {
        auto &f = rows[i].factors;
        Real e = y[i];
        for (size_t j = 0; j < columns; ++j) {
            auto effect = b[j] * (j ? f[j - 1] : 1.L);
            e -= effect;
            linked[j] += growth * effect;
        }
        // Diagonal of HC1 sandwich via the rows of R^-1 Q^T.
        for (size_t j = 0; j < columns; ++j) {
            Real w = 0;
            for (size_t k = j; k < columns; ++k)
                w += inv[j][k] * q[k][i];
            hc[j] += w * w * e * e;
        }
        rss += e * e;
        residual += e * growth;
        rf += f[6] * growth;
        growth *= 1 + rows[i].r;
    }
    constexpr std::array names = {"intercept", "Mkt-RF", "SMB", "HML", "RMW", "CMA", "WML"};
    auto total = residual + rf;
    for (size_t j = 0; j < columns; ++j) {
        auto se = std::sqrt(hc[j] * n / (n - columns));
        out["coefficients"].push_back({{"factor", names[j]},
                                       {"beta", b[j]},
                                       {"se", se},
                                       {"t", se > 1.e-14L ? json(b[j] / se) : json(nullptr)},
                                       {"linked", linked[j]}});
        total += linked[j];
    }
    require(std::isfinite(growth) && std::abs(total - (growth - 1)) < 1.e-8L,
            "Factor contribution mismatch");
    out["r2"] = std::clamp(1 - rss / ss, 0.L, 1.L);
    out["adjusted_r2"] = 1 - rss / ss * (n - 1) / (n - columns);
    out["residual_vol"] = std::sqrt(252 * rss / (n - columns));
    out["return"] = growth - 1;
    out["rf"] = rf;
    out["residual"] = residual;
    return out;
}
json factor_view(const json &daily, const DriverData &data) {
    json out = {{"issue", data.factor_issue}, {"vintage", data.factor_vintage}};
    if (!data.factor_issue.empty())
        return out;
    std::vector<Observation> account, stocks;
    size_t missing = 0;
    for (auto &day : daily) {
        auto d = str(day, "date");
        auto it = data.factors.find(d);
        if (it == data.factors.end()) {
            ++missing;
            continue;
        }
        account.push_back({d, day.at("return").get<Real>(), it->second});
        if (day.at("carry_return").is_number())
            stocks.push_back({d, day.at("carry_return").get<Real>(), it->second});
    }
    out["missing"] = missing;
    out["account"] = regression(account);
    out["stocks"] = regression(stocks);
    if (account.empty()) {
        out["issue"] = "no_common_days";
        return out;
    }
    auto mean = std::accumulate(account.begin(), account.end(), 0.L,
                                [](Real a, const auto &b) { return a + b.r; }) /
                account.size();
    auto shock = std::max_element(account.begin(), account.end(), [mean](auto &a, auto &b) {
        return std::abs(a.r - mean) < std::abs(b.r - mean);
    });
    out["excluded"] = shock->date;
    auto filtered = account;
    filtered.erase(filtered.begin() + (shock - account.begin()));
    out["sensitivity"] = regression(filtered);
    return out;
}
} // namespace reach::drivers
