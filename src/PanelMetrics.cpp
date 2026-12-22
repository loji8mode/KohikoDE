#include "PanelMetrics.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>

namespace Kohiko
{
std::optional<CpuTimes> CpuTimes::Read(const std::filesystem::path& path)
{
    std::ifstream in(path);
    std::string name;
    std::array<unsigned long long, 8> values{};
    if (!(in >> name) || name != "cpu") return {};
    for (auto& value : values)
        if (!(in >> value)) return {};
    // Linux accounts guest time in user/nice already.
    return CpuTimes{values[0] + values[1] + values[2] + values[5] + values[6] + values[7],
                    values[3] + values[4]};
}

std::optional<int> CpuTimes::Utilization(CpuTimes old, CpuTimes next)
{
    if (next.busy < old.busy || next.idle < old.idle) return {};
    const auto busy = next.busy - old.busy, idle = next.idle - old.idle;
    if (busy == 0 && idle == 0) return {};
    return int(std::lround(100.0 * busy / (double(busy) + idle)));
}

std::vector<CpuSensor> CpuSensor::Find(const std::filesystem::path& root)
{
    std::vector<CpuSensor> result;
    std::error_code ec;
    for (auto chip = std::filesystem::directory_iterator(root, ec);
         !ec && chip != std::filesystem::directory_iterator{}; chip.increment(ec))
    {
        std::string driver;
        std::ifstream(chip->path() / "name") >> driver;
        if (driver != "k10temp" && driver != "coretemp" && driver != "zenpower") continue;
        for (int i = 1; i <= 64; ++i)
        {
            const auto base = chip->path() / ("temp" + std::to_string(i));
            std::string label;
            std::ifstream labels(base.string() + "_label");
            std::getline(labels, label);
            int priority = 0;
            if (label == "Tdie" || label.starts_with("Package id ")) priority = 3;
            else if (label == "Tctl" || (driver == "k10temp" && i == 1 && label.empty())) priority = 2;
            else if (driver == "coretemp" && label.starts_with("Core ")) priority = 1;
            if (priority) result.push_back({base.string() + "_input", driver + " · " +
                                            (label.empty() ? "CPU control temperature" : label), priority});
        }
    }
    return result;
}

std::optional<int> CpuSensor::Read() const
{
    long value = 0;
    if (!(std::ifstream(input) >> value) || value < -40000 || value > 150000) return {};
    return int(std::lround(value / 1000.0));
}

PanelMetrics::~PanelMetrics()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_one();
    if (m_worker.joinable()) m_worker.join();
}

void PanelMetrics::Configure(bool cpu, bool temperature)
{
    {
        std::lock_guard lock(m_mutex);
        if (cpu == m_cpu && temperature == m_temperature) return;
        m_cpu = cpu;
        m_temperature = temperature;
        m_values = {};
        ++m_revision;
        if (!m_worker.joinable() && (cpu || temperature))
            m_worker = std::thread(&PanelMetrics::Run, this);
    }
    m_wake.notify_one();
}

PanelValues PanelMetrics::Values() const
{
    std::lock_guard lock(m_mutex);
    return m_values;
}

void PanelMetrics::Run()
{
    using namespace std::chrono_literals;
    std::optional<CpuTimes> previous;
    std::vector<CpuSensor> sensors;
    unsigned configuration = 0;
    auto discover = std::chrono::steady_clock::time_point{};
    std::unique_lock lock(m_mutex);
    while (!m_stop)
    {
        m_wake.wait(lock, [&] { return m_stop || m_cpu || m_temperature; });
        if (m_stop) break;
        const bool cpu = m_cpu, temp = m_temperature;
        const auto revision = m_revision;
        lock.unlock();
        if (configuration != revision)
        {
            configuration = revision;
            previous.reset();
            sensors.clear();
            discover = {};
        }
        PanelValues sample;
        if (cpu)
        {
            auto state = CpuTimes::Read("/proc/stat");
            if (state && previous) sample.cpu = CpuTimes::Utilization(*previous, *state);
            previous = state;
        }
        if (temp)
        {
            auto now = std::chrono::steady_clock::now();
            if (now >= discover)
            {
                sensors = CpuSensor::Find("/sys/class/hwmon");
                discover = now + 30s;
            }
            int priority = 0;
            for (auto& sensor : sensors)
                if (auto value = sensor.Read(); value && (sensor.priority > priority ||
                    (sensor.priority == priority && *value > sample.temperature.value_or(-41))))
                {
                    priority = sensor.priority;
                    sample.temperature = value;
                    sample.sensor = sensor.name;
                }
        }
        lock.lock();
        if (revision == m_revision) m_values = std::move(sample);
        m_wake.wait_for(lock, 2s, [&] { return m_stop || m_revision != revision; });
    }
}
}
