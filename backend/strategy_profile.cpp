#include "strategy_profile.hpp"
#include "imports.hpp"
#include <fcntl.h>
#include <filesystem>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace reach {
namespace {
namespace fs = std::filesystem;
constexpr size_t limit = 8 * 1024 * 1024;
struct File {
    int fd;
    ~File() {
        if (fd >= 0)
            ::close(fd);
    }
};
bool private_dir(const std::string &path) {
    struct stat s{};
    if (::lstat(path.c_str(), &s) != 0) {
        require(errno == ENOENT, "Cannot access strategy directory");
        return false;
    }
    require(S_ISDIR(s.st_mode) && s.st_uid == getuid() && !(s.st_mode & 0077),
            "Expected private strategy directory");
    return true;
}
bool valid_label(const std::string &s) {
    return !s.empty() && s.size() <= 96 && s.front() != ' ' && s.back() != ' ' &&
           s != "unallocated" && s != "未分配" && s != "现金与账户项目" &&
           std::none_of(s.begin(), s.end(), [](unsigned char ch) { return ch < 32 || ch == 127; });
}
json read_json(const StrategyFiles &files, const std::string &kind) {
    if (!private_dir(files.directory))
        return json::object();
    auto path = files.directory + "/" + files.scope + "." + kind + ".json";
    File f{open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)};
    if (f.fd < 0) {
        require(errno == ENOENT, "Cannot open strategy profile");
        return json::object();
    }
    struct stat s{};
    require(!fstat(f.fd, &s) && S_ISREG(s.st_mode) && s.st_uid == getuid() && !(s.st_mode & 0077) &&
                s.st_size > 0 && s.st_size <= static_cast<off_t>(limit),
            "Invalid private strategy file");
    std::string raw(static_cast<size_t>(s.st_size), '\0');
    size_t i = 0;
    while (i < raw.size()) {
        auto n = ::read(f.fd, raw.data() + i, raw.size() - i);
        require(n > 0, "Cannot read strategy file");
        i += static_cast<size_t>(n);
    }
    auto doc = json::parse(raw, nullptr, false);
    require(doc.is_object() && doc.value("scope", "") == files.scope &&
                doc.value("mode", "") == files.mode && doc.value("type", "") == kind &&
                doc.value("version", 0) == 1,
            "Mismatched strategy file");
    return doc;
}
void save(const std::string &dest, const std::string &data) {
    require(data.size() <= limit, "Too many strategy overrides");
    auto tmp = dest + ".XXXXXX";
    File f{mkstemp(tmp.data())};
    require(f.fd >= 0, "Cannot stage strategy overrides");
    size_t i = 0;
    while (i < data.size()) {
        auto n = ::write(f.fd, data.data() + i, data.size() - i);
        if (n <= 0)
            break;
        i += static_cast<size_t>(n);
    }
    if (i != data.size() || fsync(f.fd) || ::rename(tmp.c_str(), dest.c_str())) {
        ::unlink(tmp.c_str());
        throw std::runtime_error("Cannot save strategy overrides");
    }
}
} // namespace
StrategyFiles::StrategyFiles(const std::string &workspace, const std::string &root,
                             const std::string &owner)
    : mode(workspace) {
    require(mode == "test" || mode == "user", "Strategies unavailable in demo");
    flex_account(mode, owner);
    scope = hash("ReachTerminal.strategy.v1/" + mode + "/" + owner);
    if (mode == "test")
        directory = (fs::path(root) / "synthetic-strategy").string();
    else {
        const char *home = std::getenv("HOME");
        require(home && fs::path(home).is_absolute(), "Missing home directory");
        directory = (fs::path(home) / ".local/share/ReachTerminal/strategy").string();
    }
}
StrategyProfile StrategyFiles::load() const {
    StrategyProfile p;
    auto meta = read_json(*this, "metadata"), over = read_json(*this, "labels");
    if (!meta.empty()) {
        p.instruments = meta.at("instruments");
        p.cash = meta.at("cash");
        p.closes = meta.value("closes", json::object());
        require(p.closes.is_object(), "Invalid trade close metadata");
        p.historical_fx = meta.value("historical_fx", json::object());
        require(p.historical_fx.is_object(), "Invalid historical rates");
        p.vintage = str(meta, "vintage");
        date(p.vintage);
        require(p.instruments.is_object() && p.cash.is_object(), "Invalid strategy metadata");
    }
    if (!over.empty()) {
        p.labels = over.at("labels");
        require(p.labels.is_object(), "Invalid strategy overrides");
        for (auto &[key, v] : p.labels.items())
            require((key.starts_with("buy:") || key.starts_with("ibkr:")) && v.is_string() &&
                        valid_label(v.get<std::string>()),
                    "Invalid strategy label");
    }
    return p;
}
std::string StrategyFiles::revision(const json &labels) const {
    return hash(scope + "/" + labels.dump());
}
json StrategyFiles::update(const json &request, const json &ledger,
                           const std::string &owner) const {
    require(request.is_object() && request.size() == 4 && request.contains("label") &&
                request.at("label").is_string() && request.contains("as_of"),
            "Invalid label request");
    auto key = str(request, "key"), label = request.at("label").get<std::string>();
    require((label.empty() || valid_label(label)) && label.find(owner) == std::string::npos,
            "Invalid strategy label");
    bool found = false;
    const auto prefix = "ibkr:" + owner + ":";
    for (auto &t : ledger.at("trades")) {
        auto tid = str(t, "id");
        if (str(t, "account") == owner && str(t, "source") == "IBKR Flex history" &&
            str(t, "date") <= str(request, "as_of") && dec(t, "quantity") > 0 &&
            tid.starts_with(prefix) &&
            (key == str(t, "instrument") || key == "buy:" + tid.substr(prefix.size()))) {
            found = true;
            break;
        }
    }
    require(found, "Expected an existing Flex instrument or purchase");
    if (!private_dir(directory)) {
        std::error_code ec;
        fs::create_directories(fs::path(directory).parent_path(), ec);
        require(!ec && (::mkdir(directory.c_str(), 0700) == 0 || errno == EEXIST) &&
                    private_dir(directory),
                "Cannot initialize private strategy directory");
    }
    File lock{open(directory.c_str(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY)};
    require(lock.fd >= 0 && flock(lock.fd, LOCK_EX) == 0, "Cannot lock strategy settings");
    auto labels = load().labels;
    require(str(request, "revision") == revision(labels), "Strategy labels changed. Reload first.");
    if (label.empty())
        labels.erase(key);
    else
        labels[key] = label;
    json updated = {
        {"mode", mode}, {"scope", scope}, {"type", "labels"}, {"version", 1}, {"labels", labels}};
    save(directory + "/" + scope + ".labels.json", updated.dump());
    return {{"saved", true}, {"revision", revision(labels)}};
}
} // namespace reach
