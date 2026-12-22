// filewatch.cpp - Linux file system event logger (inotify, recursive)
// Build: g++ -O2 -std=c++17 -o filewatch filewatch.cpp
// Run:   sudo ./filewatch /home /etc /var
//        sudo ./filewatch -o /var/log/filewatch.log /home
//        sudo ./filewatch -ex /home/mr_omid/projects -ex /home/mr_omid/.cache /home
//        sudo ./filewatch -ex /home/a,/home/b -o out.log /home
//        sudo ./filewatch            (defaults to /)

#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>
#include <poll.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <unordered_map>
#include <vector>
#include <iostream>
#include <fstream>
#include <dirent.h>
#include <fnmatch.h>
#include <limits.h>

static const uint32_t MASK =
    IN_CREATE | IN_DELETE | IN_CLOSE_WRITE |
    IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB |
    IN_DELETE_SELF | IN_MOVE_SELF;

static int inotify_fd = -1;
static std::unordered_map<int, std::string> wd_path;
static std::ofstream log_file;
static std::string log_path;          // absolute path of our own log file
static std::vector<std::string> excludes;
static volatile sig_atomic_t running = 1;

static void on_signal(int) { running = 0; }

static std::string now_str() {
    time_t t = time(nullptr);
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

// Normalize: make absolute, collapse duplicate slashes, strip trailing '/'.
static std::string normalize_path(const std::string &p) {
    std::string abs;
    if (!p.empty() && p[0] == '/') {
        abs = p;
    } else {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd))) abs = std::string(cwd) + "/" + p;
        else abs = p;
    }
    std::string out;
    out.reserve(abs.size());
    for (char c : abs) {
        if (c == '/' && !out.empty() && out.back() == '/') continue;
        out += c;
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

static bool has_wildcard(const std::string &s) {
    return s.find_first_of("*?[") != std::string::npos;
}

// A path is excluded if it equals an excluded path, lives under it,
// or matches a wildcard pattern.
static bool is_excluded(const std::string &path) {
    std::string p = normalize_path(path);
    for (const auto &ex : excludes) {
        if (has_wildcard(ex)) {
            if (fnmatch(ex.c_str(), p.c_str(), FNM_PATHNAME) == 0) return true;
        } else if (p == ex) {
            return true;
        } else if (p.size() > ex.size() && p.compare(0, ex.size(), ex) == 0 &&
                   (ex == "/" || p[ex.size()] == '/')) {
            return true;
        }
    }
    return false;
}

static bool is_own_log(const std::string &p) {
    return !log_path.empty() && normalize_path(p) == log_path;
}

static void log_event(const std::string &action, const std::string &path) {
    std::string line = "[" + now_str() + "] " + path + " " + action;
    std::cout << line << std::endl;
    if (log_file.is_open()) {
        log_file << line << std::endl;
        log_file.flush();
        // Safety cap: rotate at 100 MB so the log can never fill the disk.
        if (log_file.tellp() > 100LL * 1024 * 1024) {
            log_file.close();
            std::string old = log_path + ".1";
            rename(log_path.c_str(), old.c_str());
            log_file.open(log_path, std::ios::app);
        }
    }
}

static void add_watch_recursive(const std::string &path) {
    if (is_own_log(path) || is_excluded(path)) return;
    int wd = inotify_add_watch(inotify_fd, path.c_str(), MASK);
    if (wd < 0) {
        if (errno != ENOENT && errno != EACCES && errno != ENOTDIR)
            std::cerr << "inotify_add_watch(" << path << "): "
                      << strerror(errno) << std::endl;
        return;
    }
    wd_path[wd] = path;

    DIR *dir = opendir(path.c_str());
    if (!dir) return;
    struct dirent *ent;
    while ((ent = readdir(dir)) != nullptr) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        std::string child = path;
        if (child.back() != '/') child += '/';
        child += ent->d_name;
        struct stat st;
        if (lstat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            // avoid symlink loops: lstat means symlinks are not S_ISDIR
            add_watch_recursive(child);
        }
    }
    closedir(dir);
}

static std::string join_path(const std::string &dir, const std::string &name) {
    if (name.empty()) return dir;
    if (dir == "/") return "/" + name;
    return dir + "/" + name;
}

static void usage(const char *prog) {
    std::cerr << "Usage: " << prog << " [-o <logfile>] [-ex <path>]... [path...]\n"
              << "  -o  <file>   output log file (default: ./filewatch.log)\n"
              << "  -ex <path>   exclude path (repeatable, comma-separated or wildcard)\n";
}

int main(int argc, char **argv) {
    std::vector<std::string> roots;
    std::string out_arg;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-o") {
            if (i + 1 >= argc) { usage(argv[0]); return 1; }
            out_arg = argv[++i];
        } else if (a == "-ex") {
            if (i + 1 >= argc) { usage(argv[0]); return 1; }
            std::string list = argv[++i];
            size_t start = 0;
            while (start <= list.size()) {
                size_t comma = list.find(',', start);
                std::string item = (comma == std::string::npos)
                                       ? list.substr(start)
                                       : list.substr(start, comma - start);
                if (!item.empty()) excludes.push_back(normalize_path(item));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        } else if (a == "-h" || a == "--help") {
            usage(argv[0]);
            return 0;
        } else {
            roots.push_back(a);
        }
    }
    if (roots.empty()) roots.emplace_back("/");

    inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_fd < 0) {
        std::cerr << "inotify_init1 failed: " << strerror(errno) << std::endl;
        return 1;
    }

    log_path = normalize_path(out_arg.empty() ? "filewatch.log" : out_arg);
    log_file.open(log_path, std::ios::app);
    if (!log_file.is_open())
        std::cerr << "Warning: could not open " << log_path << std::endl;
    else
        std::cout << "Logging to " << log_path << std::endl;

    for (const auto &ex : excludes)
        std::cout << "Excluding " << ex << std::endl;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    for (const auto &r : roots) {
        struct stat st;
        if (stat(r.c_str(), &st) != 0) {
            std::cerr << "Cannot access " << r << ": " << strerror(errno) << std::endl;
            continue;
        }
        if (S_ISDIR(st.st_mode))
            add_watch_recursive(r);
        else {
            // Watch parent dir for a single file
            std::string p = r;
            size_t slash = p.find_last_of('/');
            std::string parent = (slash == std::string::npos) ? "." :
                                 (slash == 0 ? "/" : p.substr(0, slash));
            if (is_excluded(p)) continue;
            int wd = inotify_add_watch(inotify_fd, parent.c_str(), MASK);
            if (wd >= 0) wd_path[wd] = parent;
        }
    }

    std::cout << "Watching " << roots.size() << " path(s). Press Ctrl+C to stop."
              << std::endl;

    const size_t BUF_LEN = 64 * 1024;
    std::vector<char> buf(BUF_LEN);

    while (running) {
        struct pollfd pfd{inotify_fd, POLLIN, 0};
        int pr = poll(&pfd, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            std::cerr << "poll failed: " << strerror(errno) << std::endl;
            break;
        }
        if (pr == 0) continue;

        ssize_t len = read(inotify_fd, buf.data(), buf.size());
        if (len < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            std::cerr << "read failed: " << strerror(errno) << std::endl;
            break;
        }

        for (ssize_t i = 0; i < len;) {
            auto *ev = reinterpret_cast<struct inotify_event *>(buf.data() + i);
            i += sizeof(struct inotify_event) + ev->len;

            auto it = wd_path.find(ev->wd);
            if (it == wd_path.end()) continue;
            std::string base = it->second;
            std::string name = (ev->len > 0) ? std::string(ev->name) : "";
            std::string full = join_path(base, name);

            // Never react to events caused by our own log file or excluded paths.
            if (is_own_log(full) || is_excluded(full)) continue;

            bool is_dir = (ev->mask & IN_ISDIR) != 0;

            if (ev->mask & IN_CREATE) {
                log_event(is_dir ? "created (directory)" : "created", full);
                if (is_dir) add_watch_recursive(full);
            }
            if (ev->mask & IN_DELETE) {
                log_event(is_dir ? "deleted (directory)" : "deleted", full);
            }
            if (ev->mask & IN_CLOSE_WRITE) {
                log_event("updated", full);
            }
            if (ev->mask & IN_ATTRIB) {
                log_event("updated (attributes changed)", full);
            }
            if (ev->mask & IN_MOVED_FROM) {
                log_event("moved out / renamed from", full);
            }
            if (ev->mask & IN_MOVED_TO) {
                log_event("moved in / renamed to", full);
                if (is_dir) add_watch_recursive(full);
            }
            if (ev->mask & IN_DELETE_SELF) {
                log_event("deleted (watched directory itself)", base);
                wd_path.erase(ev->wd);
            }
            if (ev->mask & IN_MOVE_SELF) {
                log_event("moved (watched directory itself)", base);
            }
            if (ev->mask & IN_IGNORED) {
                wd_path.erase(ev->wd);
            }
        }
    }

    close(inotify_fd);
    if (log_file.is_open()) log_file.close();
    std::cout << "Stopped." << std::endl;
    return 0;
}
