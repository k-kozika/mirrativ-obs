#pragma once
#include <QByteArray>
#include <QList>
#include <cstdint>

namespace mr
{
struct AvcConfig {
    QByteArray sps, pps;
    int lengthSize = 4;
};
AvcConfig config(const QByteArray &extra);
QByteArray avcFrame(const QByteArray &input, int lengthSize, bool &idr);
QByteArray message(int track, int type, uint64_t time, const QByteArray &payload);
} // namespace mr
