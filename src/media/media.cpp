#include "media.hpp"
#include <QtEndian>
#include <stdexcept>

namespace mr
{
static void require(bool valid)
{
    if (!valid)
        throw std::invalid_argument("H.264 のデータ形式を読み取れません。");
}
static int startCode(const QByteArray &s, qsizetype pos)
{
    if (pos + 3 > s.size() || s[pos] || s[pos + 1])
        return 0;
    if (s[pos + 2] == 1)
        return 3;
    return pos + 4 <= s.size() && !s[pos + 2] && s[pos + 3] == 1 ? 4 : 0;
}
static QList<QByteArray> split(const QByteArray &s, int lengthSize, bool annex)
{
    QList<QByteArray> units;
    for (qsizetype p = 0; p < s.size();) {
        qsizetype end;
        if (annex) {
            int prefix = startCode(s, p);
            require(prefix != 0);
            p += prefix;
            end = p;
            while (end < s.size() && !startCode(s, end))
                ++end;
        } else {
            require(lengthSize >= 1 && lengthSize <= 4 && p + lengthSize <= s.size());
            uint32_t length = 0;
            for (int i = 0; i < lengthSize; ++i)
                length = (length << 8) | uint8_t(s[p++]);
            require(length && length <= quint64(s.size() - p));
            end = p + length;
        }
        require(end > p);
        units.push_back(s.mid(p, end - p));
        p = end;
    }
    return units;
}
AvcConfig config(const QByteArray &extra)
{
    AvcConfig c;
    QList<QByteArray> units;
    if (extra.startsWith('\1')) {
        require(extra.size() >= 7);
        c.lengthSize = (extra[4] & 3) + 1;
        qsizetype p = 6;
        auto readUnits = [&](int count) {
            while (count--) {
                require(p + 2 <= extra.size());
                auto n = qFromBigEndian<quint16>(extra.constData() + p);
                p += 2;
                require(n && p + n <= extra.size());
                units.push_back(extra.mid(p, n));
                p += n;
            }
        };
        readUnits(extra[5] & 31);
        require(p < extra.size());
        readUnits(uint8_t(extra[p++]));
    } else {
        units = split(extra, 4, true);
    }
    for (const auto &n : units) {
        auto tagged = QByteArray("\0\0\0\1", 4) + n;
        if ((n[0] & 31) == 7 && c.sps.isEmpty())
            c.sps = tagged;
        if ((n[0] & 31) == 8 && c.pps.isEmpty())
            c.pps = tagged;
    }
    require(!c.sps.isEmpty() && !c.pps.isEmpty());
    return c;
}
QByteArray avcFrame(const QByteArray &input, int lengthSize, bool &idr)
{
    // A four-byte AVC length may also start with 00 00 01.
    QList<QByteArray> units;
    try {
        units = split(input, lengthSize, false);
    } catch (const std::invalid_argument &) {
        units = split(input, lengthSize, true);
    }
    QByteArray result;
    idr = false;
    for (const auto &n : units) {
        idr |= (n[0] & 31) == 5;
        quint32 len = qToBigEndian(quint32(n.size()));
        result.append(reinterpret_cast<const char *>(&len), 4);
        result.append(n);
    }
    require(!result.isEmpty());
    return result;
}
QByteArray message(int track, int type, uint64_t time, const QByteArray &payload)
{
    QByteArray out(17, 0);
    out[0] = 'M';
    out[1] = 'R';
    out[2] = char(track);
    out[4] = char(type);
    qToBigEndian(quint64(time), out.data() + 9);
    return out + payload;
}
} // namespace mr
