// SPDX-License-Identifier: AGPL-3.0-or-later
#include "capability.h"

#include <QFile>

#include <sys/xattr.h>
#include <unistd.h>

namespace Capability {

namespace {

// 来自 <linux/capability.h>
constexpr quint32 VfsCapRevisionMask = 0xFF000000u;
constexpr quint32 VfsCapFlagsEffective = 0x000001u;
constexpr quint32 VfsCapRevision1 = 0x01000000u;
constexpr quint32 VfsCapRevision2 = 0x02000000u;
constexpr quint32 VfsCapRevision3 = 0x03000000u;
constexpr int XattrCapsSzV1 = 4 + 2 * 4;      // magic + 1 × {permitted, inheritable}
constexpr int XattrCapsSzV2 = 4 + 2 * 2 * 4;  // magic + 2 × {permitted, inheritable}
constexpr int XattrCapsSzV3 = XattrCapsSzV2 + 4; // + rootid

quint32 le32(const QByteArray &d, int off)
{
    const auto *p = reinterpret_cast<const unsigned char *>(d.constData()) + off;
    return quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24);
}

} // namespace

FileCaps parseVfsCapData(const QByteArray &data)
{
    FileCaps caps;
    if (data.size() < 4)
        return caps;

    const quint32 magic = le32(data, 0);
    const quint32 rev = magic & VfsCapRevisionMask;
    int words = 0;
    switch (rev) {
    case VfsCapRevision1:
        if (data.size() != XattrCapsSzV1)
            return caps;
        caps.revision = 1;
        words = 1;
        break;
    case VfsCapRevision2:
        if (data.size() != XattrCapsSzV2)
            return caps;
        caps.revision = 2;
        words = 2;
        break;
    case VfsCapRevision3:
        if (data.size() != XattrCapsSzV3)
            return caps;
        caps.revision = 3;
        words = 2;
        caps.rootId = le32(data, XattrCapsSzV2);
        break;
    default:
        return caps;
    }

    caps.effective = (magic & VfsCapFlagsEffective) != 0;
    for (int i = 0; i < words; ++i) {
        // data[i] = { le32 permitted; le32 inheritable; }
        const int off = 4 + i * 8;
        caps.permitted |= quint64(le32(data, off)) << (32 * i);
        caps.inheritable |= quint64(le32(data, off + 4)) << (32 * i);
    }
    caps.valid = true;
    return caps;
}

FileCaps readFileCaps(const QString &path)
{
    if (path.isEmpty())
        return {};
    const QByteArray native = QFile::encodeName(path);
    char buf[64];
    const ssize_t n = ::getxattr(native.constData(), "security.capability", buf, sizeof buf);
    if (n <= 0)
        return {};
    return parseVfsCapData(QByteArray(buf, int(n)));
}

bool isRoot()
{
    return ::geteuid() == 0;
}

bool canUseRawSocket(const QString &binaryPath)
{
    return isRoot() || readFileCaps(binaryPath).grants(CapNetRaw);
}

} // namespace Capability
