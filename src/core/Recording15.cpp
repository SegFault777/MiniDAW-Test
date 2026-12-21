// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: Punch In / Out of a recording (v0.15). The rest of the recording code (pre-roll, input level) is in Session.cpp.
#include <algorithm>
#include "Session.h"

namespace core {

void Session::setPunch(bool on, double inBeat, double outBeat) {
    if (inBeat >= 0 && outBeat > inBeat + 1e-6) { m_punchIn = inBeat; m_punchOut = outBeat; }
    m_punchOn = on;
    markDirty();
}

bool Session::punchDone() const {
    return m_recording && m_punchOn && m_punchOut > m_punchIn + 1e-6 && positionBeats() >= m_punchOut - 1e-9;
}

}  // namespace core
