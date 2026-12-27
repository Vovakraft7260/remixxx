#include "controllers/controllerreconnectstate.h"

#include <QSet>
#include <cmath>

#include "control/controlobject.h"

namespace {

/// Controls that are usually mapped to a knob or fader and would cause a
/// sudden change of the sound.
bool isKnobControl(const ConfigKey& key) {
    static const QSet<QString> kItems = {
            QStringLiteral("balance"),
            QStringLiteral("booth_gain"),
            QStringLiteral("crossfader"),
            QStringLiteral("filterHigh"),
            QStringLiteral("filterLow"),
            QStringLiteral("filterMid"),
            QStringLiteral("gain"),
            QStringLiteral("headGain"),
            QStringLiteral("headMix"),
            QStringLiteral("meta"),
            QStringLiteral("mix"),
            QStringLiteral("pregain"),
            QStringLiteral("rate"),
            QStringLiteral("super1"),
            QStringLiteral("volume"),
    };
    if (kItems.contains(key.item)) {
        return true;
    }
    // parameter1, parameter2, ... of equalizers and effects
    const QString prefix = QStringLiteral("parameter");
    if (!key.item.startsWith(prefix)) {
        return false;
    }
    bool isNumber = false;
    const int number = QStringView(key.item).mid(prefix.size()).toInt(&isNumber);
    return isNumber && number > 0;
}

} // namespace

bool ControllerReconnectState::shouldIgnoreWrite(
        const ControlObject& control, double newParameter) {
    if (m_writesSuppressed) {
        return true;
    }
    if (!m_takeoverActive || !m_handlingKnobMessage) {
        return false;
    }
    const ConfigKey key = control.getKey();
    if (!isKnobControl(key)) {
        return false;
    }
    Knob& knob = m_knobs[key];
    if (knob.pickedUp) {
        return false;
    }

    const double difference = newParameter - control.getParameter();
    if (knob.previousParameter) {
        const double previousDifference =
                *knob.previousParameter - control.getParameter();
        knob.pickedUp = std::fabs(difference) <= kTolerance ||
                std::signbit(difference) != std::signbit(previousDifference);
    } else {
        knob.pickedUp = std::fabs(difference) <= kFirstValueTolerance;
    }
    knob.previousParameter = newParameter;
    return !knob.pickedUp;
}
