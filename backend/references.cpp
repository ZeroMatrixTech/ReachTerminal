#include "references.hpp"
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <unistd.h>
namespace reach {
namespace {
namespace fs = std::filesystem;
constexpr size_t limit = 2 * 1024 * 1024;
fs::path location(const std::string &mode, const std::string &root) {
    if (mode == "test")
        return fs::path(root) / "synthetic-references";
    require(mode == "user", "Benchmarks unavailable in demo");
    const char *home = std::getenv("HOME");
    require(home && fs::path(home).is_absolute(), "Missing home directory");
    return fs::path(home) / ".local/share/ReachTerminal/benchmarks";
}
void save(const fs::path &target, const std::string &body) {
    auto parent = target.parent_path();
    fs::create_directories(parent);
    require(!fs::is_symlink(parent), "Invalid reference directory");
    fs::permissions(parent, fs::perms::owner_all, fs::perm_options::replace);
    auto tmp = target.string() + ".XXXXXX";
    int fd = mkstemp(tmp.data());
    require(fd != -1, "Cannot stage reference");
    size_t off = 0;
    while (off < body.size()) {
        auto n = ::write(fd, body.data() + off, body.size() - off);
        if (n <= 0)
            break;
        off += static_cast<size_t>(n);
    }
    if (::close(fd) || off != body.size() || ::rename(tmp.c_str(), target.c_str())) {
        ::unlink(tmp.c_str());
        throw std::runtime_error("Cannot update reference");
    }
}
} // namespace
ReferencePrices parse_reference(const std::string &body, const std::string &code,
                                const std::string &vintage) {
    require(fred_endpoint(fred_base + code) && body.size() <= limit, "Invalid reference");
    date(vintage);
    ReferencePrices values;
    std::istringstream input(body);
    std::string line, prior;
    auto read = [&] {
        if (!std::getline(input, line))
            return false;
        if (line.ends_with('\r'))
            line.pop_back();
        return true;
    };
    require(read() && line == "observation_date," + code, "Reference header mismatch");
    while (read()) {
        require(line.size() >= 11 && line.size() <= 38 && line[10] == ',', "Malformed observation");
        auto key = line.substr(0, 10);
        date(key);
        require(key > prior && key <= vintage, "Invalid observation chronology");
        prior = key;
        auto raw = line.substr(11);
        if (raw.empty() || raw == ".")
            continue;
        double v = 0;
        auto end = raw.data() + raw.size();
        auto parsed = std::from_chars(raw.data(), end, v, std::chars_format::fixed);
        require(parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(v) &&
                    (code == "DGS3MO" ? (v > -100 && v < 100) : (v > 0 && v < 1e10)),
                "Invalid market observation");
        values.emplace(key, v);
    }
    require(!values.empty(), "No observations");
    return values;
}
Reference cached_reference(const std::string &mode, const std::string &root, const std::string &id,
                           const std::string &as_of) {
    date(as_of);
    require(mode == "test" || mode == "user", "Invalid reference workspace");
    Reference ref{id, {}, {}, {}};
    if (id == "ZERO")
        return ref;
    require(fred_endpoint(fred_base + id), "Unknown market series");
    try {
        auto file = location(mode, root) / (id + ".csv");
        if (!fs::exists(file)) {
            ref.issue = "not_cached";
            return ref;
        }
        require(!fs::is_symlink(file.parent_path()) && !fs::is_symlink(file) &&
                    fs::is_regular_file(file) && fs::file_size(file) <= limit + 64,
                "Invalid cache");
        std::ifstream input(file);
        std::string tag;
        std::getline(input, tag);
        std::string prefix = mode == "test" ? "SYNTHETIC," : "FRED,";
        require(tag.starts_with(prefix), "Mismatched reference workspace");
        auto vintage = tag.substr(prefix.size());
        require(mode == "test" || vintage <= today(), "Future reference vintage");
        auto values =
            parse_reference(std::string(std::istreambuf_iterator<char>(input), {}), id, vintage);
        values.erase(values.upper_bound(as_of), values.end());
        ref.fetched = vintage;
        ref.points = std::move(values);
        if (ref.points.empty())
            ref.issue = "before_series";
    } catch (const std::exception &) {
        ref.issue = "invalid_cache";
    }
    return ref;
}
json refresh_references(const std::string &mode, const std::string &root,
                        const std::function<std::string(const std::string &)> &fetch) {
    require(mode == "user", "Public fetch disabled outside user workspace");
    auto dir = location(mode, root);
    json updates = json::object();
    for (std::string id : {"NASDAQNQGIT", "SP500", "DGS3MO"}) {
        std::string stage = "download";
        try {
            auto csv = fetch(fred_base + id);
            stage = "validation";
            auto now = today();
            auto values = parse_reference(csv, id, now);
            const auto &last = values.rbegin()->first;
            auto prev = cached_reference(mode, root, id, now);
            require(values.size() >= 250 && days(last, now) <= 14 &&
                        (prev.points.empty() || last >= prev.points.rbegin()->first),
                    "Truncated or stale reference");
            // Keep the last known good vintage on an incomplete download.
            for (auto &[key, _] : prev.points)
                if (key >= values.begin()->first)
                    require(values.contains(key), "Observation missing from refresh");
            require(prev.points.empty() ||
                        days(prev.points.begin()->first, values.begin()->first) <=
                            std::max(0, days(prev.fetched, now)) + 10,
                    "Unexpected history truncation");
            stage = "storage";
            save(dir / (id + ".csv"), "FRED," + now + "\n" + csv);
            updates[id] = {{"updated", true}, {"through", last}, {"count", values.size()}};
        } catch (const std::exception &) {
            updates[id] = {{"updated", false}, {"issue", stage}};
        }
    }
    return updates;
}
} // namespace reach
