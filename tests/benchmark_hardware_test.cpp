// Benchmark tab · hardware names and machine fingerprint (study of 9 Dec 2026, plan step 5): real names
// give the expected model, an unknown name breaks nothing, the fingerprint hides what must stay private.

#include "mining/benchmark_hardware.h"

#include <QCoreApplication>

#include <iostream>
#include <stdexcept>
#include <string>

using namespace pgn::mining::bench;

namespace {
int checks = 0;
void need(bool ok, const std::string& why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
void cpu(const char* raw, const char* vendor, const char* model)
{
    const auto n = normalizeCpu(QString::fromUtf8(raw));
    need(n.vendor == QLatin1String(vendor) && n.model == QLatin1String(model),
         std::string("CPU ") + raw + " -> " + n.vendor.toStdString() + " / " + n.model.toStdString());
}
void gpu(const char* raw, const char* vendor, const char* model)
{
    const auto n = normalizeGpu(QString::fromUtf8(raw));
    need(n.vendor == QLatin1String(vendor) && n.model == QLatin1String(model),
         std::string("GPU ") + raw + " -> " + n.vendor.toStdString() + " / " + n.model.toStdString());
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        cpu("AMD Ryzen 9 7950X 16-Core Processor", "amd", "ryzen 9 7950x");
        cpu("AMD Ryzen 7 5800X3D 8-Core Processor           ", "amd", "ryzen 7 5800x3d");
        cpu("AMD Ryzen 5 5600G with Radeon Graphics", "amd", "ryzen 5 5600g");
        cpu("AMD Ryzen 7 7840HS w/ Radeon 780M Graphics", "amd", "ryzen 7 7840hs");
        cpu("AMD Ryzen Threadripper PRO 5995WX 64-Cores", "amd", "ryzen threadripper pro 5995wx");
        cpu("AMD EPYC 7763 64-Core Processor", "amd", "epyc 7763");
        cpu("AMD Ryzen 5 3600 6-Core Processor", "amd", "ryzen 5 3600");
        cpu("AMD Ryzen 9 9950X3D 16-Core Processor", "amd", "ryzen 9 9950x3d");
        cpu("Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz", "intel", "core i7-9700k");
        cpu("13th Gen Intel(R) Core(TM) i9-13900K", "intel", "core i9-13900k");
        cpu("12th Gen Intel(R) Core(TM) i5-12400F", "intel", "core i5-12400f");
        cpu("Intel(R) Core(TM) Ultra 7 155H", "intel", "core ultra 7 155h");
        cpu("Intel(R) Core(TM) i5-8250U CPU @ 1.60GHz", "intel", "core i5-8250u");
        cpu("Intel(R) Xeon(R) CPU E5-2680 v4 @ 2.40GHz", "intel", "xeon e5-2680 v4");
        cpu("Intel(R) Pentium(R) Gold G6400 CPU @ 4.00GHz", "intel", "pentium gold g6400");
        cpu("Intel(R) Celeron(R) N4020 CPU @ 1.10GHz", "intel", "celeron n4020");
        cpu("11th Gen Intel(R) Core(TM) i7-1165G7 @ 2.80GHz", "intel", "core i7-1165g7");
        cpu("Intel® Core™ i3-10100", "intel", "core i3-10100");
        cpu("Apple M2 Pro", "apple", "m2 pro");
        cpu("Apple M4", "apple", "m4");
        cpu("Qualcomm Snapdragon X Elite - X1E80100", "other", "qualcomm snapdragon x elite - x1e80100");
        cpu("", "other", "unknown");

        gpu("NVIDIA GeForce RTX 4070 SUPER", "nvidia", "rtx 4070 super");
        gpu("NVIDIA GeForce RTX 3060 Laptop GPU", "nvidia", "rtx 3060 laptop");
        gpu("NVIDIA GeForce GTX 1080 Ti", "nvidia", "gtx 1080 ti");
        gpu("NVIDIA GeForce RTX 5090", "nvidia", "rtx 5090");
        gpu("NVIDIA GeForce RTX 4090 D", "nvidia", "rtx 4090 d");
        gpu("NVIDIA GeForce RTX 3080", "nvidia", "rtx 3080");
        gpu("NVIDIA RTX A4000", "nvidia", "rtx a4000");
        gpu("NVIDIA A100-SXM4-80GB", "nvidia", "a100-sxm4-80gb");
        gpu("NVIDIA GeForce GTX 1650", "nvidia", "gtx 1650");
        gpu("AMD Radeon RX 7900 XTX", "amd", "rx 7900 xtx");
        gpu("AMD Radeon(TM) Graphics", "amd", "radeon graphics");
        gpu("AMD Radeon PRO W7900", "amd", "pro w7900");
        gpu("Intel(R) Arc(TM) A770 Graphics", "intel", "arc a770");
        gpu("Intel(R) UHD Graphics 630", "intel", "uhd graphics 630");
        gpu("Apple M2 Pro", "apple", "m2 pro");
        gpu("Moore Threads MTT S80", "other", "moore threads mtt s80");
        gpu("   ", "other", "unknown");

        need(formName(true, false) == "laptop" && formName(false, false) == "desktop" && formName(false, true) == "server", "form");
        need(powerName(true, false) == "mains" && powerName(false, false) == "battery" && powerName(true, true) == "saver", "power");

        const QString genesis(64, QLatin1Char('1')), uuidA = "GPU-9b4a9af7-c0e9-a061-212b-9d31188a24ac",
                      uuidB = "GPU-00000000-1111-2222-3333-444444444444", system = "c6a1e1f0-2b9f-4c11-9d7e-0123456789ab";
        const auto one = machineFingerprint(genesis, "key-one", {uuidA, uuidB}, "25/97/2", system);
        need(one.size() == 64, "a SHA-256 in hex");
        need(one == machineFingerprint(genesis, "key-one", {uuidB, uuidA.toUpper()}, "25/97/2", system), "GPU order and case do not matter");
        need(one != machineFingerprint(genesis, "key-two", {uuidA, uuidB}, "25/97/2", system), "same machine, two keys: two fingerprints");
        need(one != machineFingerprint(genesis, "key-one", {uuidA}, "25/97/2", system), "a card removed: a new machine");
        need(!one.contains(QStringLiteral("9b4a9af7")) && !one.contains(QStringLiteral("c6a1e1f0")), "no UUID nor system id in the output");
    } catch (const std::exception& error) {
        std::cerr << "FAIL benchmark hardware after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS benchmark hardware: " << checks << " checks\n";
    return 0;
}
