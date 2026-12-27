#include "controllers/controllerreconnectstate.h"

#include <gtest/gtest.h>

#include <memory>

#include "control/controlpotmeter.h"
#include "control/controlpushbutton.h"
#include "test/mixxxtest.h"

namespace {

const QString kGroup = QStringLiteral("[Channel1]");

class ControllerReconnectStateTest : public MixxxTest {
  protected:
    void SetUp() override {
        m_pVolume = std::make_unique<ControlPotmeter>(
                ConfigKey(kGroup, QStringLiteral("volume")), 0.0, 1.0);
        m_pVolume->set(0.8);
    }

    /// Moves the fader like a controller does
    /// @return true if Mixxx followed
    bool moveVolume(double parameter) {
        m_state.setHandlingKnobMessage(true);
        const bool ignored = m_state.shouldIgnoreWrite(*m_pVolume, parameter);
        m_state.setHandlingKnobMessage(false);
        if (!ignored) {
            m_pVolume->setParameter(parameter);
        }
        return !ignored;
    }

    std::unique_ptr<ControlPotmeter> m_pVolume;
    ControllerReconnectState m_state;
};

TEST_F(ControllerReconnectStateTest, InactiveByDefault) {
    EXPECT_TRUE(moveVolume(0.0));
}

TEST_F(ControllerReconnectStateTest, FaderMovedWhileUnpluggedDoesNotJump) {
    m_state.startTakeover();
    EXPECT_FALSE(moveVolume(0.0));
    EXPECT_FALSE(moveVolume(0.3));
    EXPECT_FALSE(moveVolume(0.7));
    EXPECT_DOUBLE_EQ(0.8, m_pVolume->get());
    // Reaches the current value, from now on Mixxx follows
    EXPECT_TRUE(moveVolume(0.79));
    EXPECT_TRUE(moveVolume(0.2));
}

TEST_F(ControllerReconnectStateTest, FaderMovedPastCurrentValueIsPickedUp) {
    m_state.startTakeover();
    EXPECT_FALSE(moveVolume(0.5));
    EXPECT_TRUE(moveVolume(0.95));
}

TEST_F(ControllerReconnectStateTest, UntouchedFaderWorksImmediately) {
    m_state.startTakeover();
    // A fast move skips some positions
    EXPECT_TRUE(moveVolume(0.73));
    EXPECT_TRUE(moveVolume(0.5));
}

TEST_F(ControllerReconnectStateTest, ButtonsAreNotIgnored) {
    m_state.startTakeover();
    // e.g. a button that mutes a deck
    EXPECT_FALSE(m_state.shouldIgnoreWrite(*m_pVolume, 0.0));

    ControlPushButton play(ConfigKey(kGroup, QStringLiteral("play")));
    m_state.setHandlingKnobMessage(true);
    EXPECT_FALSE(m_state.shouldIgnoreWrite(play, 1.0));
}

TEST_F(ControllerReconnectStateTest, EveryKnobIsPickedUpSeparately) {
    ControlPotmeter eq(ConfigKey(QStringLiteral("[EqualizerRack1_[Channel1]_Effect1]"),
                               QStringLiteral("parameter1")),
            0.0,
            1.0);
    eq.set(0.5);
    m_state.startTakeover();
    EXPECT_TRUE(moveVolume(0.8));
    m_state.setHandlingKnobMessage(true);
    EXPECT_TRUE(m_state.shouldIgnoreWrite(eq, 0.0));
    EXPECT_FALSE(m_state.shouldIgnoreWrite(eq, 0.5));
}

TEST_F(ControllerReconnectStateTest, SuppressedWrites) {
    m_state.setWritesSuppressed(true);
    EXPECT_TRUE(m_state.shouldIgnoreReset());
    EXPECT_FALSE(moveVolume(0.8));
    m_state.setWritesSuppressed(false);
    EXPECT_FALSE(m_state.shouldIgnoreReset());
    EXPECT_TRUE(moveVolume(0.0));
}

} // namespace
