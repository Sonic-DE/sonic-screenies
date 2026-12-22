/* SPDX-FileCopyrightText: 2026 Spectacle contributors
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */
#include "PlatformStartup.h"

using namespace Qt::StringLiterals;

namespace PlatformStartup {

bool isSupportedX11Session(const QString& platformName, const QString& xdgSessionType)
{
    if (platformName != u"xcb"_s) {
        return false;
    }
    // startx sessions report "tty"; only XWayland under a Wayland session is unsupported.
    return xdgSessionType.compare(u"wayland"_s, Qt::CaseInsensitive) != 0;
}

} // namespace PlatformStartup
