#include "waveform/renderers/allshader/waveformrenderbeat.h"

#include <QDomNode>

#include "engine/engine.h"
#include "moc_waveformrenderbeat.cpp"
#include "rendergraph/geometry.h"
#include "rendergraph/material/rgbamaterial.h"
#include "rendergraph/vertexupdaters/rgbavertexupdater.h"
#include "skin/legacy/skincontext.h"
#include "track/track.h"
#include "waveform/renderers/waveformwidgetrenderer.h"
#include "waveform/waveform.h"
#include "waveform/waveformwidgetfactory.h"
#include "widget/wskincolor.h"

using namespace rendergraph;

namespace {
constexpr float kBarLineWidth = 2.f;
// Size of the triangles at both ends of the bar lines
constexpr float kBarMarkerSize = 6.f;
constexpr float kBeatAlphaScale = 0.5f;
} // namespace

namespace allshader {

WaveformRenderBeat::WaveformRenderBeat(WaveformWidgetRenderer* waveformWidget,
        ::WaveformRendererAbstract::PositionSource type)
        : ::WaveformRendererAbstract(waveformWidget),
          m_isSlipRenderer(type == ::WaveformRendererAbstract::Slip) {
    initForRectangles<RGBAMaterial>(0);
    setUsePreprocess(true);
}

void WaveformRenderBeat::setup(const QDomNode& node, const SkinContext& skinContext) {
    m_color = QColor(skinContext.selectString(node, QStringLiteral("BeatColor")));
    m_color = WSkinColor::getCorrectColor(m_color).toRgb();
}

void WaveformRenderBeat::draw(QPainter* painter, QPaintEvent* event) {
    Q_UNUSED(painter);
    Q_UNUSED(event);
    DEBUG_ASSERT(false);
}

void WaveformRenderBeat::preprocess() {
    if (!preprocessInner()) {
        geometry().allocate(0);
        markDirtyGeometry();
    }
}

bool WaveformRenderBeat::preprocessInner() {
    const TrackPointer trackInfo = m_pWaveformRenderer->getTrackInfo();

    if (!trackInfo || (m_isSlipRenderer && !m_pWaveformRenderer->isSlipActive())) {
        return false;
    }

#ifdef __STEM__
    const bool isStemTrack = trackInfo && trackInfo->hasStem() &&
            trackInfo->getWaveform() && trackInfo->getWaveform()->hasStem();
    const bool splitStemTracks = isStemTrack &&
            WaveformWidgetFactory::instance()->isStemSplitTracks();
#else
    constexpr bool splitStemTracks = false;
#endif

    auto positionType = m_isSlipRenderer ? ::WaveformRendererAbstract::Slip
                                         : ::WaveformRendererAbstract::Play;

    mixxx::BeatsPointer trackBeats = trackInfo->getBeats();
    if (!trackBeats) {
        return false;
    }

    int alpha = m_pWaveformRenderer->getBeatGridAlpha();
    if (alpha == 0) {
        return false;
    }

    const qreal devicePixelRatio = m_pWaveformRenderer->getDevicePixelRatio();

    m_color.setAlphaF(alpha / 100.0f);

    const double trackSamples = m_pWaveformRenderer->getTrackSamples();
    if (trackSamples <= 0.0) {
        return false;
    }

    const double firstDisplayedPosition =
            m_pWaveformRenderer->getFirstDisplayedPosition(positionType);
    const double lastDisplayedPosition =
            m_pWaveformRenderer->getLastDisplayedPosition(positionType);

    const auto startPosition = mixxx::audio::FramePos::fromEngineSamplePos(
            firstDisplayedPosition * trackSamples);
    const auto endPosition = mixxx::audio::FramePos::fromEngineSamplePos(
            lastDisplayedPosition * trackSamples);

    if (!startPosition.isValid() || !endPosition.isValid()) {
        return false;
    }

    const float rendererBreadth = m_pWaveformRenderer->getBreadth();

    const int numVerticesPerLine = 6; // 2 triangles
    const int numVerticesPerBarMarkers = 6; // 2 triangles

    // Count the number of beats in the range to reserve space in the m_vertices vector.
    // Note that we could also use
    //   int numBearsInRange = trackBeats->numBeatsInRange(startPosition, endPosition);
    // for this, but there have been reports of that method failing with a DEBUG_ASSERT.
    const bool hasDownbeats = trackBeats->hasDownbeats();
    const auto firstIt = trackBeats->iteratorFrom(startPosition);
    const int firstBeatInBar = trackBeats->beatInBar(firstIt).value_or(0);
    int numBeatsInRange = 0;
    int numBarsInRange = 0;
    for (auto it = firstIt; it != trackBeats->cend() && *it <= endPosition; ++it) {
        if (hasDownbeats &&
                (firstBeatInBar + numBeatsInRange) % mixxx::Beats::kBeatsPerBar == 0) {
            numBarsInRange++;
        }
        numBeatsInRange++;
    }

    const int numBoxesPerBeat = (m_isSlipRenderer && splitStemTracks)
            ? mixxx::kMaxSupportedStems
            : 1;
    // The slip renderer only covers a part of the waveform and has no bar markers
    const int reserved = numBeatsInRange * numVerticesPerLine * numBoxesPerBeat +
            (m_isSlipRenderer ? 0 : numBarsInRange * numVerticesPerBarMarkers);
    geometry().allocate(reserved);

    RGBAVertexUpdater vertexUpdater{geometry().vertexDataAs<Geometry::RGBAColoredPoint2D>()};

    // If the bars are known, the first beat of each bar is highlighted by
    // drawing it wider, with a triangle at both ends, and dimming all other beats.
    const auto toVector = [](const QColor& color, float alphaScale) {
        return QVector4D(static_cast<float>(color.redF()),
                static_cast<float>(color.greenF()),
                static_cast<float>(color.blueF()),
                static_cast<float>(color.alphaF()) * alphaScale);
    };
    const QVector4D barColor = toVector(m_color, 1.f);
    const QVector4D beatColor = toVector(m_color, hasDownbeats ? kBeatAlphaScale : 1.f);

    const float boxBreadth = splitStemTracks
            ? rendererBreadth / static_cast<float>(mixxx::kMaxSupportedStems)
            : rendererBreadth;

    int beatInBar = firstBeatInBar;
    for (auto it = firstIt; it != trackBeats->cend() && *it <= endPosition; ++it) {
        const bool isBar = hasDownbeats && beatInBar == 0;
        beatInBar = (beatInBar + 1) % mixxx::Beats::kBeatsPerBar;

        double beatPosition = it->toEngineSamplePos();
        double xBeatPoint =
                m_pWaveformRenderer->transformSamplePositionInRendererWorld(
                        beatPosition, positionType);

        xBeatPoint = qRound(xBeatPoint * devicePixelRatio) / devicePixelRatio;

        const float x1 = static_cast<float>(xBeatPoint);
        const float x2 = x1 + (isBar ? kBarLineWidth : 1.f);
        const QVector4D& color = isBar ? barColor : beatColor;

        if (m_isSlipRenderer && splitStemTracks) {
            for (int stemIdx = 0; stemIdx < mixxx::kMaxSupportedStems; ++stemIdx) {
                const float posy1 = stemIdx * boxBreadth;
                const float posy2 = posy1 + boxBreadth / 2.f;
                vertexUpdater.addRectangle({x1, posy1}, {x2, posy2}, color);
            }
        } else {
            vertexUpdater.addRectangle({x1, 0.f},
                    {x2, m_isSlipRenderer ? rendererBreadth / 2 : rendererBreadth},
                    color);
        }

        if (isBar && !m_isSlipRenderer) {
            const float center = (x1 + x2) / 2.f;
            vertexUpdater.addTriangle({center - kBarMarkerSize, 0.f},
                    {center + kBarMarkerSize, 0.f},
                    {center, kBarMarkerSize},
                    color);
            vertexUpdater.addTriangle({center - kBarMarkerSize, rendererBreadth},
                    {center + kBarMarkerSize, rendererBreadth},
                    {center, rendererBreadth - kBarMarkerSize},
                    color);
        }
    }
    markDirtyGeometry();

    DEBUG_ASSERT(reserved == vertexUpdater.index());

    return true;
}

} // namespace allshader
