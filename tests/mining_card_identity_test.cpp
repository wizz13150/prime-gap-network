#include "app/horizon_mining_card.h"

#include <cassert>

int main()
{
    using namespace pgn;
    using namespace pgn::app;
    const QString cuda = "GPU-12345678-9abc-def0-1234-56789abcdef0";
    const QString uuid = "OPENCL-UUID-12345678-9abc-def0-1234-56789abcdef0";
    const QString pci = "OPENCL-PCI-0000:03:00.0";
    assert(miningCardToken(cuda.toStdString()) == "123456789abcdef0123456789abcdef0");
    assert(miningCardToken(pci.toStdString()) == "opencl-pci-0000-03-00-0");
    for (const auto& id : {cuda, uuid, pci}) {
        const auto token = miningCardToken(id.toStdString());
        assert(miningCardIdentityFromToken(token) == id.toStdString());
    }
    assert(!isMiningCardIdentity("OPENCL-PCI-0000:03:20.0"));
    assert(!isMiningCardIdentity("OPENCL-PCI-0000-03-00-0"));
    assert(miningCardIdentityFromToken("opencl-pci-0000.03.00:0").empty());
    assert(miningCardPathId(pci.toStdString()) == "OPENCL-PCI-0000-03-00-0");

    const QJsonObject rtx{{"id", cuda}, {"implementation_architecture", 86}, {"power_watts", 245},
        {"temperature_c", 62}, {"memory_total_bytes", "25769803776"}};
    QJsonObject opencl{{"id", pci}, {"backend", "opencl"}, {"engine_qualified", true}, {"memory_total_bytes", 8589934592LL}};
    assert(!miningHardwareArchitecture(opencl));
    opencl.insert("implementation_architecture", 0);
    assert(miningHardwareArchitecture(opencl) == 0);
    assert(miningHardwareArchitecture(rtx) == 86);
    auto refused = opencl;
    refused.insert("engine_qualified", false);
    assert(!miningHardwareArchitecture(refused));

    QJsonObject packet{{"schema", "PGN_LOCAL_HARDWARE_V1"}, {"available", true}, {"devices", QJsonArray{opencl, rtx}}};
    const auto sample = miningHardwareSnapshot(packet);
    assert(sample && sample->devices.size() == 2);
    assert(sample->devices[0].deviceId == pci && sample->devices[0].memoryTotalBytes == "8589934592");
    assert(!sample->devices[0].powerWatts && !sample->devices[0].temperatureC);
    assert(sample->devices[1].deviceId == cuda && sample->devices[1].powerWatts == 245 && sample->devices[1].temperatureC == 62);
    packet.insert("devices", QJsonArray{opencl, opencl});
    assert(!miningHardwareSnapshot(packet));
}
