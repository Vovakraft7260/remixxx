#pragma once

#include <QHash>
#include <vector>

#include "controllers/midi/midimessage.h"
#include "controllers/midi/midiutils.h"
#include "util/duration.h"

/// Remembers which buttons (notes) are pressed at the moment, so that they can
/// be released if the controller is unplugged before the user lets go of them.
/// Otherwise e.g. a held cue button or a touched jog wheel would be stuck.
class MidiHeldButtons {
  public:
    /// Notes that are on for longer than this are probably not held by a hand,
    /// but are the position of a switch which should be left alone.
    static constexpr mixxx::Duration kMaxHoldTime = mixxx::Duration::fromSeconds(30);

    void track(unsigned char status,
            unsigned char control,
            unsigned char value,
            mixxx::Duration now) {
        const MidiOpCode opCode = MidiUtils::opCodeFromStatus(status);
        if (opCode != MidiOpCode::NoteOn && opCode != MidiOpCode::NoteOff) {
            return;
        }
        const MidiKey key(MidiUtils::statusFromOpCodeAndChannel(MidiOpCode::NoteOn,
                                  MidiUtils::channelFromStatus(status)),
                control);
        if (opCode == MidiOpCode::NoteOn && value > 0) {
            m_pressedAt.insert(key.key, now);
        } else {
            m_pressedAt.remove(key.key);
        }
    }

    /// Returns the Note On keys of all held buttons and forgets them.
    std::vector<MidiKey> takeHeld(mixxx::Duration now) {
        std::vector<MidiKey> held;
        for (auto it = m_pressedAt.constBegin(); it != m_pressedAt.constEnd(); ++it) {
            if (now - it.value() <= kMaxHoldTime) {
                MidiKey key;
                key.key = it.key();
                held.push_back(key);
            }
        }
        m_pressedAt.clear();
        return held;
    }

  private:
    QHash<uint16_t, mixxx::Duration> m_pressedAt;
};
