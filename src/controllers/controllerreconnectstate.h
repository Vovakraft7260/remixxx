#pragma once

#include <QHash>
#include <optional>

#include "preferences/configobject.h"

class ControlObject;

/// Protects the running set while a controller is plugged in.
///
/// Every Controller owns one. It answers a single question for all writes that
/// come from the controller or its script: should this write be ignored?
/// There are two reasons to say yes:
///
/// - Writes are suppressed. While an unplugged controller is shut down and set
///   up again, its script runs shutdown() and init() like after a restart.
///   These functions often reset controls, but effects, loops etc. have to stay
///   as the user left them.
/// - Takeover is active. Knobs and faders may have been moved while the
///   controller was unplugged, or never matched Mixxx if it was just added.
///   Each one is ignored until it reaches the current value, so the sound
///   doesn't jump.
///
/// Only used in the controller thread.
class ControllerReconnectState {
  public:
    /// The first position of a knob or fader is accepted within this distance,
    /// because a knob that wasn't moved while unplugged may skip some positions
    /// when it is moved quickly.
    static constexpr double kFirstValueTolerance = 0.1;
    static constexpr double kTolerance = 3.0 / 128;

    void setWritesSuppressed(bool suppressed) {
        m_writesSuppressed = suppressed;
    }

    /// Let every knob and fader pick up the current value first.
    void startTakeover() {
        m_takeoverActive = true;
        m_knobs.clear();
    }

    void stopTakeover() {
        m_takeoverActive = false;
        m_knobs.clear();
    }

    /// Takeover only applies to writes caused by messages that can come from
    /// knobs and faders. A button that resets a control has to work always.
    void setHandlingKnobMessage(bool isKnobMessage) {
        m_handlingKnobMessage = isKnobMessage;
    }

    /// @param newParameter the new value in the range 0 to 1, see
    /// ControlObject::getParameter()
    bool shouldIgnoreWrite(const ControlObject& control, double newParameter);

    bool shouldIgnoreReset() const {
        return m_writesSuppressed;
    }

  private:
    struct Knob {
        std::optional<double> previousParameter;
        bool pickedUp{false};
    };

    bool m_writesSuppressed{false};
    bool m_takeoverActive{false};
    bool m_handlingKnobMessage{false};
    QHash<ConfigKey, Knob> m_knobs;
};
