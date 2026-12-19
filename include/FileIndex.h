#pragma once
#include "SearchPaths.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

namespace Kohiko
{
struct FileHit
{
    std::string path;
    bool directory;
    int score;
};

class FileIndex
{
public:
    explicit FileIndex(std::function<void()> notify);
    ~FileIndex();
    void Configure(SearchPaths paths, bool rebuild = false);
    void Rebuild();
    void Query(const std::string& folded);
    bool Collect(std::vector<FileHit>& results);
    bool Pending() const;
private:
    void Index();
    void Search();
    void Refresh();
    std::function<void()> m_notify;
    mutable std::mutex m_lock;
    std::atomic<bool> m_stop{false};
    std::atomic<unsigned> m_revision{0}, m_available{0}, m_request{0};
    unsigned m_finished = 0;
    bool m_reset = false, m_deliver = false;
    SearchPaths m_paths;
    std::string m_query;
    std::vector<FileHit> m_hits;
    int m_update, m_find;
    std::thread m_index, m_search;
};
}
