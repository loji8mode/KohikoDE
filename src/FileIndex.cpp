#include "FileIndex.h"
#include "Utils.h"
#include <glib.h>
#include "AtomicFile.h"
#include "LauncherScoring.h"

#include <sqlite3.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <stdexcept>
#include <unordered_set>

namespace Kohiko
{
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void Wake(int fd)
{
    if (fd < 0) return;
    while (eventfd_write(fd, 1) < 0 && errno == EINTR)
    {
    }
}

void Drain(int fd)
{
    eventfd_t count;
    while (eventfd_read(fd, &count) < 0 && errno == EINTR)
    {
    }
}

struct Activity
{
    std::atomic<bool>& flag;
    explicit Activity(std::atomic<bool>& value) : flag(value) { flag = true; }
    ~Activity() { flag = false; }
};

struct Db
{
    sqlite3* handle = nullptr;
    Db(const fs::path& path, bool write)
    {
        int mode = write ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY;
        if (sqlite3_open_v2(path.c_str(), &handle, mode | SQLITE_OPEN_NOFOLLOW, nullptr) != SQLITE_OK)
        {
            sqlite3_close(handle);
            throw std::runtime_error("Cannot open search database");
        }
        sqlite3_busy_timeout(handle, 250);
        sqlite3_exec(handle, "PRAGMA cache_size=-2048; PRAGMA temp_store=MEMORY;", nullptr, nullptr, nullptr);
    }
    ~Db() { sqlite3_close(handle); }
    void Exec(const char* sql)
    {
        if (sqlite3_exec(handle, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot update search database");
    }
};

class Statement
{
    sqlite3_stmt* stmt = nullptr;

  public:
    Statement(Db& db, const char* sql)
    {
        if (sqlite3_prepare_v2(db.handle, sql, -1, &stmt, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare search query");
    }
    ~Statement() { sqlite3_finalize(stmt); }
    Statement& Bind(const std::string& key, int slot = 1)
    {
        if (slot == 1) sqlite3_reset(stmt);
        sqlite3_bind_text(stmt, slot, key.data(), key.size(), SQLITE_TRANSIENT);
        return *this;
    }
    bool Next()
    {
        int rc = sqlite3_step(stmt);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE)
            throw std::runtime_error("Search database busy or full");
        return rc == SQLITE_ROW;
    }
    std::string Get(int i = 0) { return reinterpret_cast<const char*>(sqlite3_column_text(stmt, i)); }
    std::string Scalar()
    {
        auto result = Next() ? Get() : "";
        sqlite3_reset(stmt);
        return result;
    }
};

bool Readable(const fs::path& path, bool directory, bool mount = false)
{
    struct stat st{};
    if (lstat(path.c_str(), &st) || (directory ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode))) return false;
    if (st.st_uid != getuid() && !(mount && st.st_uid == 0)) return false;
    return access(path.c_str(), directory ? R_OK | X_OK : R_OK) == 0;
}

bool RealDirectory(const fs::path& path)
{
    std::error_code ec;
    return fs::canonical(path, ec) == path && !ec;
}

// Indexed prefix lookup handles short terms. FTS5 trigrams handle arbitrary
// substrings without scanning every filename for each key.
constexpr const char* Schema = R"SQL(
PRAGMA journal_mode=WAL;
PRAGMA synchronous=NORMAL;
CREATE TABLE IF NOT EXISTS metadata(identity TEXT);
CREATE TABLE IF NOT EXISTS locations(path TEXT PRIMARY KEY);
CREATE TABLE IF NOT EXISTS dirs(path TEXT PRIMARY KEY, stamp TEXT);
CREATE TABLE IF NOT EXISTS items(path TEXT PRIMARY KEY, parent TEXT, name TEXT, dir INTEGER);
CREATE INDEX IF NOT EXISTS children ON items(parent,dir);
CREATE INDEX IF NOT EXISTS prefix ON items(name);
CREATE VIRTUAL TABLE IF NOT EXISTS words USING fts5(name,content='items',tokenize='trigram',detail=none);
CREATE TRIGGER IF NOT EXISTS add_word AFTER INSERT ON items BEGIN
 INSERT INTO words(rowid,name) VALUES(new.rowid,new.name);
END;
CREATE TRIGGER IF NOT EXISTS del_word AFTER DELETE ON items BEGIN
 INSERT INTO words(words,rowid,name) VALUES('delete',old.rowid,old.name);
END;
)SQL";

struct WatchSet
{
    int fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    int mounts = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
    std::map<int, std::string> dirs;
    std::set<std::string> missing;
    bool limited = false;
    ~WatchSet()
    {
        if (fd >= 0) close(fd);
        if (mounts >= 0) close(mounts);
    }
    void Add(const std::string& dir)
    {
        if (dirs.size() >= 8192 || fd < 0)
        {
            limited = true;
            return;
        }
        int wd = inotify_add_watch(fd, dir.c_str(),
                                   IN_ONLYDIR | IN_DONT_FOLLOW | IN_CREATE | IN_DELETE | IN_MOVED_FROM |
                                       IN_MOVED_TO | IN_ATTRIB | IN_MOVE_SELF | IN_DELETE_SELF | IN_UNMOUNT);
        if (wd >= 0)
            dirs[wd] = dir;
        else
            limited = true;
    }

    // Missing configured roots can be created again without a mount event.
    void Parent(fs::path path)
    {
        std::error_code ec;
        while (path.has_relative_path() && !fs::is_directory(path, ec))
        {
            missing.insert(path);
            path = path.parent_path();
        }
        if (path != "/" && RealDirectory(path)) Add(path);
    }

    bool Changes(std::set<std::string>& dirty, const SearchPaths& options)
    {
        alignas(inotify_event) char buffer[16384];
        ssize_t bytes;
        while ((bytes = read(fd, buffer, sizeof(buffer))) > 0)
        {
            for (ssize_t i = 0; i < bytes;)
            {
                auto event = reinterpret_cast<inotify_event*>(buffer + i);
                i += sizeof(*event) + event->len;
                if (event->mask & (IN_Q_OVERFLOW | IN_UNMOUNT | IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED))
                    return false;
                if (!dirs.contains(event->wd)) continue;
                auto& dir = dirs.at(event->wd);
                auto path = fs::path(dir) / (event->len ? event->name : "");
                if (missing.contains(path)) return false;
                if (!event->len) return false;
                if (!options.Skip(path)) dirty.insert(dir);
            }
        }
        return true;
    }
};

std::string Stamp(const std::string& dir)
{
    struct stat st{};
    if (stat(dir.c_str(), &st)) return "";
    return std::to_string(st.st_dev) + ":" + std::to_string(st.st_ino) + ":" + std::to_string(st.st_mtim.tv_sec) +
           ":" + std::to_string(st.st_mtim.tv_nsec);
}

void RemoveTree(Db& db, const std::string& path)
{
    for (auto sql : {"DELETE FROM items WHERE path=?1 OR (path>=?2 AND path<?3)",
                     "DELETE FROM dirs WHERE path=?1 OR (path>=?2 AND path<?3)"})
        Statement(db, sql).Bind(path).Bind(path + "/", 2).Bind(path + "0", 3).Next();
}

void Traverse(Db& db, WatchSet& watch, const SearchPaths& options, const Mounts& mounts,
              const std::vector<std::string>& roots, const std::set<std::string>& dirty,
              const std::function<bool()>& cancel, const std::function<void()>& publish)
{
    bool full = dirty.empty();
    std::deque<std::string> todo;
    if (full)
        todo.assign(roots.begin(), roots.end());
    else
        todo.assign(dirty.begin(), dirty.end());
    Statement previous(db, "SELECT stamp FROM dirs WHERE path=?");
    Statement save(db, "INSERT OR REPLACE INTO dirs VALUES(?,?)");
    Statement children(db, "SELECT path FROM items WHERE parent=? AND dir=1");
    Statement add(db, "INSERT OR IGNORE INTO items VALUES(?,?,?,?)");
    Statement remove(db, "DELETE FROM items WHERE parent=?");
    Statement count(db, "SELECT count(*) FROM items");
    auto cache = SearchPaths::Cache();
    auto status = cache / "status";
    auto last = std::chrono::steady_clock::now();
    size_t seen = std::stoull(count.Scalar()), processed = 0;
    bool capped = false;
    std::unordered_set<std::string> visited;
    db.Exec("BEGIN IMMEDIATE");
    while (!todo.empty() && !cancel())
    {
        auto dir = std::move(todo.front());
        todo.pop_front();
        if (!visited.insert(dir).second) continue;
        bool root = std::find(roots.begin(), roots.end(), dir) != roots.end();
        if (!root && dirty.contains(dir) && previous.Bind(dir).Scalar().empty()) continue;
        if ((!root && mounts.all.contains(dir)) || !RealDirectory(dir) || !Readable(dir, true, root))
        {
            RemoveTree(db, dir);
            continue;
        }
        watch.Add(dir);
        auto stamp = Stamp(dir);
        bool changed = dirty.contains(dir) || stamp.empty() || previous.Bind(dir).Scalar() != stamp;
        std::set<std::string> old;
        children.Bind(dir);
        while (children.Next())
        {
            if (changed)
                old.insert(children.Get());
            else
                todo.push_back(children.Get());
        }
        if (!changed) continue;
        // Reconcile just this directory. Unchanged children keep their own rows.
        remove.Bind(dir).Next();
        seen -= std::min(seen, size_t(sqlite3_changes(db.handle)));
        std::error_code ec;
        fs::directory_iterator it(dir, ec), end;
        for (; !ec && it != end; it.increment(ec))
        {
            if (cancel()) break;
            const auto& path = it->path();
            if (path == cache || !g_utf8_validate(path.c_str(), -1, nullptr) || mounts.all.contains(path) ||
                options.Skip(path))
                continue;
            std::error_code err;
            auto type = it->symlink_status(err);
            bool directory = fs::is_directory(type);
            if (err || (!directory && !fs::is_regular_file(type)) || !Readable(path, directory)) continue;
            if (directory && options.defaults && fs::exists(path / "pyvenv.cfg", err)) continue;
            if (seen >= 500000)
            {
                capped = true;
                break;
            }
            if (directory)
            {
                if (!old.erase(path) || full) todo.push_back(path);
            }
            add.Bind(path)
                .Bind(dir, 2)
                .Bind(Scoring::Fold(path.filename()), 3)
                .Bind(directory ? "1" : "0", 4)
                .Next();
            seen += sqlite3_changes(db.handle);
            if (++processed % 256 == 0)
            {
                std::this_thread::sleep_for(2ms);
                if (std::chrono::steady_clock::now() - last > 500ms)
                {
                    AtomicWrite(status, "Indexing  ·  " + std::to_string(seen) + " entries");
                    last = std::chrono::steady_clock::now();
                }
            }
        }
        if (cancel()) break;
        for (auto& lost : old)
            RemoveTree(db, lost);
        save.Bind(dir).Bind(ec || capped ? "" : stamp, 2).Next();
        if (processed >= 2048)
        {
            db.Exec("COMMIT; BEGIN IMMEDIATE");
            publish();
            processed = 0;
        }
        if (capped) break;
    }
    if (cancel())
    {
        db.Exec("ROLLBACK");
        return;
    }
    db.Exec("COMMIT");
    AtomicWrite(status, (capped          ? "Limit reached"
                         : watch.limited ? "Limited watches"
                                         : "Ready") +
                            std::string("  ·  ") + count.Scalar() + " entries  ·  " +
                            std::to_string(roots.size()) + " locations");
    publish();
}
}

FileIndex::FileIndex(std::function<void()> notify)
    : m_notify(std::move(notify))
{
}

FileIndex::~FileIndex()
{
    m_stop = true;
    ++m_request;
    Wake(m_update);
    Wake(m_find);
    if (m_index.joinable()) m_index.join();
    if (m_search.joinable()) m_search.join();
    if (m_update >= 0) close(m_update);
    if (m_find >= 0) close(m_find);
}

void FileIndex::Configure(SearchPaths paths, bool rebuild)
{
    if (paths.enabled)
    {
        if (m_update < 0) m_update = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (m_find < 0) m_find = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (m_update < 0 || m_find < 0) return;
    }
    std::lock_guard guard(m_lock);
    if (m_revision && paths == m_paths && !rebuild) return;
    m_paths = std::move(paths);
    m_reset = m_paths.enabled && (m_reset || rebuild);
    if (!m_paths.enabled) m_query.clear();
    ++m_revision;
    ++m_request;
    m_hits.clear();
    m_deliver = true;
    if (!m_query.empty() && m_paths.enabled && !m_search.joinable())
        m_search = std::thread(&FileIndex::Search, this);
    if (m_paths.enabled && !m_index.joinable()) m_index = std::thread(&FileIndex::Index, this);
    Wake(m_update);
    m_notify();
}

void FileIndex::Rebuild()
{
    std::lock_guard guard(m_lock);
    if (!m_paths.enabled || !m_index.joinable()) return;
    m_reset = true;
    ++m_revision;
    Wake(m_update);
}

void FileIndex::Index()
{
    setpriority(PRIO_PROCESS, 0, 10);
    while (!m_stop)
    {
        m_available = 0;
        Drain(m_update);
        std::unique_lock lock(m_lock);
        auto options = m_paths;
        bool reset = m_reset;
        m_reset = false;
        auto revision = m_revision.load();
        lock.unlock();
        auto cancel = [&] { return m_stop || revision != m_revision; };
        if (!options.enabled)
        {
            // No timer, directory watches, open database or status writes while paused.
            pollfd fd{m_update, POLLIN, 0};
            if (!cancel()) poll(&fd, 1, -1);
            continue;
        }
        Activity active(m_active);
        auto cache = SearchPaths::Cache();
        try
        {
            if (mkdir(cache.c_str(), 0700) && errno != EEXIST) throw std::runtime_error("Cache unavailable");
            struct stat st{};
            if (lstat(cache.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 077))
                throw std::runtime_error("Search directory must be private");
            {
                WatchSet watch;
                Mounts mounts;
                auto roots = options.Roots();
                for (auto& path : Utils::Split(options.extra, ';'))
                    if (SearchPaths::Allowed(Utils::Trim(path)) && mounts.Local(Utils::Trim(path)))
                        watch.Parent(Utils::Trim(path));
                if (cancel()) continue;
                Db db(cache / "index.sqlite", true);
                sqlite3_progress_handler(db.handle, 500,
                    [](void* raw) -> int { return (*static_cast<decltype(cancel)*>(raw))(); }, &cancel);
                chmod((cache / "index.sqlite").c_str(), 0600);
                db.Exec(Schema);
                std::string identity =
                    std::to_string(options.defaults) + ":" + options.excluded + ":" + options.disabled;
                db.Exec("BEGIN");
                if (reset || Statement(db, "SELECT identity FROM metadata").Scalar() != identity)
                {
                    db.Exec("DELETE FROM items; DELETE FROM dirs; DELETE FROM metadata; DELETE FROM locations;");
                    Statement(db, "INSERT INTO metadata VALUES(?)").Bind(identity).Next();
                }
                // A missing disk must not force a rebuild of all other locations.
                std::set<std::string> known;
                Statement locations(db, "SELECT path FROM locations");
                while (locations.Next()) known.insert(locations.Get());
                for (const auto& path : known)
                    if (std::find(roots.begin(), roots.end(), path) == roots.end())
                    {
                        RemoveTree(db, path);
                        Statement(db, "DELETE FROM locations WHERE path=?").Bind(path).Next();
                        Statement(db, "DELETE FROM dirs WHERE path=?").Bind(fs::path(path).parent_path()).Next();
                    }
                for (const auto& path : roots)
                    if (!known.contains(path))
                        Statement(db, "INSERT INTO locations VALUES(?)").Bind(path).Next();
                if (cancel()) continue;
                db.Exec("COMMIT");
                m_available = revision;
                AtomicWrite(cache / "status", "Checking file index…");
                Refresh();
                std::set<std::string> dirty;
                while (!cancel())
                {
                    Traverse(db, watch, options, mounts, roots, dirty, cancel, [&] { Refresh(); });
                    if (cancel()) break;
                    dirty.clear();
                    pollfd fds[] = {{m_update, POLLIN, 0}, {watch.fd, POLLIN, 0}, {watch.mounts, POLLPRI, 0}};
                    bool rearm = false;
                    while (dirty.empty() && !cancel())
                    {
                        int n = poll(fds, 3, watch.limited ? 600000 : -1);
                        if (n < 0 && errno == EINTR) continue;
                        if (n <= 0 || fds[0].revents || fds[2].revents)
                        {
                            rearm = true;
                            break;
                        }
                        std::this_thread::sleep_for(70ms);
                        if (!watch.Changes(dirty, options))
                        {
                            rearm = true;
                            break;
                        }
                    }
                    if (rearm) break;
                }
                continue;
            }
        }
        catch (const std::exception& e)
        {
            if (cancel()) continue;
            struct stat st{};
            if (!lstat(cache.c_str(), &st) && S_ISDIR(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077))
                AtomicWrite(cache / "status", e.what());
            Refresh();
        }
        pollfd fd{m_update, POLLIN, 0};
        if (!cancel()) poll(&fd, 1, -1);
    }
}

void FileIndex::Query(const std::string& folded)
{
    std::lock_guard guard(m_lock);
    if (!m_paths.enabled || folded == m_query) return;
    m_query = folded;
    ++m_request;
    m_hits.clear();
    m_deliver = false;
    if (folded.empty() || !m_paths.enabled || m_find < 0)
    {
        m_finished = m_request.load();
        return;
    }
    if (!m_search.joinable()) m_search = std::thread(&FileIndex::Search, this);
    Wake(m_find);
}

void FileIndex::Refresh()
{
    std::lock_guard guard(m_lock);
    if (!m_query.empty() && m_search.joinable())
    {
        ++m_request;
        Wake(m_find);
    }
}

bool FileIndex::Collect(std::vector<FileHit>& results)
{
    std::lock_guard guard(m_lock);
    if (!m_deliver) return false;
    m_deliver = false;
    results = std::move(m_hits);
    return true;
}

bool FileIndex::Pending() const
{
    std::lock_guard guard(m_lock);
    return m_paths.enabled && !m_query.empty() && m_finished != m_request;
}

void FileIndex::Search()
{
    while (!m_stop)
    {
        pollfd fd{m_find, POLLIN, 0};
        if (poll(&fd, 1, -1) < 0) continue;
        Drain(m_find);
        if (m_stop) return;
        std::unique_lock lock(m_lock);
        auto q = m_query;
        unsigned request = m_request;
        auto options = m_paths;
        lock.unlock();
        std::vector<FileHit> hits;
        try
        {
            if (options.enabled && m_available.load() == m_revision.load() && !q.empty() && q.size() <= 512)
            {
                Activity reading(m_reading);
                if (request != m_request) continue;
                Db db(SearchPaths::Cache() / "index.sqlite", false);
                std::pair context{&m_request, request};
                sqlite3_progress_handler(
                    db.handle, 500,
                    [](void* raw) -> int
                    {
                        auto& [current, saved] = *static_cast<decltype(context)*>(raw);
                        return current->load() != saved;
                    },
                    &context);
                auto collect = [&](Statement& find)
                {
                    while (request == m_request && hits.size() < 40 && find.Next())
                    {
                        fs::path path = find.Get();
                        auto name = find.Get(1);
                        bool dir = find.Get(2) == "1";
                        if (!RealDirectory(path.parent_path()) || !Readable(path, dir) || options.Skip(path))
                            continue;
                        int score = (q == name             ? 1200
                                     : name.starts_with(q) ? 950
                                                           : 600) -
                                    int(std::min<size_t>(name.size(), 200));
                        hits.push_back({path, dir, score});
                    }
                };
                Statement prefix(
                    db, "SELECT path,name,dir FROM items WHERE name>=? AND name<? ORDER BY name LIMIT 120");
                collect(prefix.Bind(q).Bind(q + "\xff", 2));
                if (hits.size() < 40 && g_utf8_strlen(q.c_str(), -1) >= 3 && request == m_request)
                {
                    Statement sub(db, "SELECT i.path,i.name,i.dir FROM words w JOIN items i ON i.rowid=w.rowid "
                                      "WHERE w.name LIKE ?1 AND instr(i.name,?2)>1 LIMIT 120");
                    collect(sub.Bind("%" + q + "%").Bind(q, 2));
                }
            }
        }
        catch (const std::exception&)
        { /* Cache unavailable during startup. Writer will notify. */
        }
        lock.lock();
        if (request != m_request || m_stop) continue;
        m_hits = std::move(hits);
        m_finished = request;
        m_deliver = true;
        m_notify();
    }
}
}
