#include "ClockContrast.h"
#include "PanelMetrics.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

using namespace Kohiko;

int main()
{
    auto directory = (std::filesystem::temp_directory_path() / "kohiko-panel-XXXXXX").string();
    if (!mkdtemp(directory.data())) return 1;
    const auto root = std::filesystem::path(directory);
    auto put = [&](const char* file, const char* contents) {
        auto path = root / file;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path) << contents;
    };
    put("stat", "cpu  10 1 2 30 4 5 6 7 8 9\n");
    auto sample = CpuTimes::Read(root / "stat");
    bool ok = sample && sample->busy == 31 && sample->idle == 34;
    ok &= CpuTimes::Utilization({10, 20}, {11, 23}) == 25;
    ok &= !CpuTimes::Utilization({10, 20}, {8, 30});
    ok &= !CpuTimes::Utilization({10, 20}, {10, 20});
    ok &= CpuSensor::Find(root / "absent").empty();
    put("gpu/name", "amdgpu\n");
    put("gpu/temp1_input", "99000\n");
    put("board/name", "nct6775\n");
    put("board/temp1_label", "CPU\n");
    put("board/temp1_input", "88000\n");
    put("amd/name", "k10temp\n");
    put("amd/temp1_label", "Tctl\n");
    put("amd/temp1_input", "50000\n");
    put("amd/temp2_label", "Tdie\n");
    put("amd/temp2_input", "42500\n");
    put("intel/name", "coretemp\n");
    put("intel/temp1_label", "Package id 0\n");
    put("intel/temp1_input", "41000\n");
    put("intel/temp2_label", "Core 0\n");
    put("intel/temp2_input", "41000000\n");
    const auto sensors = CpuSensor::Find(root);
    ok &= sensors.size() == 4;
    for (const auto& sensor : sensors)
    {
        if (sensor.name.find("Tdie") != std::string::npos) ok &= sensor.priority == 3 && sensor.Read() == 43;
        if (sensor.name.find("Tctl") != std::string::npos) ok &= sensor.priority == 2 && sensor.Read() == 50;
        if (sensor.name.find("Core 0") != std::string::npos) ok &= !sensor.Read();
    }
    const std::array bright{.85, .98, .9}, dark{.02, .03, .05}, mixed{.99, .02, .96};
    ok &= ClockContrast::Choose(bright).ink == 0 && !ClockContrast::Choose(bright).shadow;
    ok &= ClockContrast::Choose(dark).ink == 0xffffff && !ClockContrast::Choose(dark).shadow;
    ok &= ClockContrast::Choose(mixed).ink == 0 && ClockContrast::Choose(mixed).shadow;
    ok &= ClockContrast::Luminance(0, 1, 0) > ClockContrast::Luminance(0, 0, 1);
    std::filesystem::remove_all(root);
    if (ok) std::cout << "PASS: Linux CPU deltas, CPU-only sensor discovery, missing sensors and regional contrast\n";
    return ok ? 0 : 1;
}
