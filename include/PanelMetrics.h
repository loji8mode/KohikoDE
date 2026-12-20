#pragma once

#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace Kohiko
{
struct PanelValues
{
    std::optional<int> cpu;
    std::optional<int> temperature;
    std::string sensor;
    bool operator==(const PanelValues&) const = default;
};

struct CpuTimes
{
    unsigned long long busy = 0, idle = 0;
    static std::optional<CpuTimes> Read(const std::filesystem::path&);
    static std::optional<int> Utilization(CpuTimes previous, CpuTimes current);
};

struct CpuSensor
{
    std::filesystem::path input;
    std::string name;
    int priority = 0;
    static std::vector<CpuSensor> Find(const std::filesystem::path&);
    std::optional<int> Read() const;
};

class PanelMetrics
{
public:
    ~PanelMetrics();
    void Configure(bool cpu, bool temperature);
    PanelValues Values() const;

private:
    void Run();
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_cpu = false, m_temperature = false, m_stop = false;
    unsigned m_revision = 0;
    PanelValues m_values;
    std::thread m_worker;
};
}
