#include <QJsonDocument>
#include "media/media.hpp"
#include "network/session.hpp"
#include <QJsonArray>
#include <iostream>
#include <stdexcept>
using namespace mr;
static void check(bool ok)
{
    if (!ok)
        throw std::runtime_error("check failed");
}
int main()
{
    auto hex = [](const char *s) { return QByteArray::fromHex(s); };
    check(message(2, 1, 1000000000, hex("1190")) == hex("4d5202000100000000000000003b9aca001190"));
    auto c = config(hex("01420028ffe100046742002801000268ce"));
    check(c.sps == hex("0000000167420028") && c.pps == hex("0000000168ce"));
    c = config(c.sps + c.pps);
    bool idr = false;
    check(avcFrame(hex("00000165aa0000000111bb"), 4, idr) == hex("0000000265aa0000000211bb") && idr);
    check(avcFrame(hex("0000000241bb"), 4, idr) == hex("0000000241bb") && !idr);
    auto json =
        QJsonDocument::fromJson(
            R"({"streaming_settings":[{"name":"Web","width":1920,"height":1080,"fps":60,"video_bitrate":6000000,"audio_bitrate":128000,"video_codec":"avc1.420028","audio_codec":"mp4a.40.2"}]})")
            .object();
    auto owned =
        QJsonDocument::fromJson(
            R"({"high_quality_available":1,"custom_resolutions":{"h":"1280x720"},"custom_video_bitrates":{"high":8000}})")
            .object();
    auto q = qualities(json, owned);
    check(q.size() == 18 && q[0].fps == 60 && q[0].video == 8000 && q[1].width == 1280);
    q = qualities({}, {});
    check(q.size() == 16 && q[0].fps == 20);
    std::cout << "MR packets and quality presets OK\n";
}
