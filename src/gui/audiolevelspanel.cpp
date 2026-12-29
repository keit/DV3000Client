#include "audiolevelspanel.h"

#include <QCheckBox>
#include <QGroupBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include <cmath>

#include "audio_gain.h"
#include "theme.h"

namespace {
// 50 = unity, so say what the number means in dB.
QString volumeTooltip(const QString &what, int v) {
    float gain = sliderToGain(v);
    if (gain <= 0.0f) return what + ": muted";
    return QString("%1: %2 dB").arg(what).arg(20.0 * std::log10(gain), 0, 'f', 1);
}

// Same green/amber/red look as the Settings dialog's input meter, with a
// darker copy of the gradient as the empty track so the whole scale is
// visible even at low levels.
QProgressBar *makeMeter() {
    auto *bar = new QProgressBar;
    bar->setRange(0, 100);
    bar->setTextVisible(false);
    bar->setFixedHeight(10);
    bar->setStyleSheet(
        "QProgressBar { border: 1px solid gray; background: qlineargradient(x1:0, y1:0, x2:1, y2:0,"
        "  stop:0 #2e6b32, stop:0.7 #2e6b32, stop:0.85 #8a5a00, stop:1 #8a2424); }"
        "QProgressBar::chunk { background: qlineargradient(x1:0, y1:0, x2:1, y2:0,"
        "  stop:0 #4CAF50, stop:0.7 #4CAF50, stop:0.85 #ff9800, stop:1 #f44336); }");
    return bar;
}

// extra, if given, goes at the right of the "Volume" label's row.
QSlider *makeSlider(QGroupBox *box, const QString &what, QProgressBar *meter, QWidget *extra = nullptr) {
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(0, 100);
    slider->setValue(50);
    slider->setToolTip(volumeTooltip(what, 50));
    QObject::connect(slider, &QSlider::valueChanged, slider, [slider, what](int v) { slider->setToolTip(volumeTooltip(what, v)); });

    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(8, 4, 8, 6);
    layout->setSpacing(2);
    if (extra) {
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel("Volume"));
        row->addStretch();
        row->addWidget(extra);
        layout->addLayout(row);
    } else {
        layout->addWidget(new QLabel("Volume"));
    }
    layout->addWidget(slider);
    layout->addWidget(meter);
    return slider;
}
} // namespace

AudioLevelsPanel::AudioLevelsPanel(Style style, QWidget *parent) : QWidget(parent) {
    m_micLevel = makeMeter();
    m_speakerLevel = makeMeter();
    m_record = new QPushButton("\u25CF Record");
    m_record->setCheckable(true);
    m_record->setEnabled(false);
    m_record->setToolTip("Record what you hear to a WAV file (File \u203A Open Recordings Folder)");
    // Red while recording, so it's hard to forget it's on.
    m_record->setStyleSheet("QPushButton:checked { background-color: #e53935; color: white; }");
    m_autoLevel = new QCheckBox("Auto level");
    m_autoLevel->setChecked(true);
    m_autoLevel->setToolTip("Even out how loud different stations are (up to 12 dB either way)");

    if (style == Style::Strip) buildStrip();
    else buildBoxes();

    connect(m_record, &QPushButton::toggled, this, &AudioLevelsPanel::recordToggled);
    connect(m_autoLevel, &QCheckBox::toggled, this, &AudioLevelsPanel::autoLevelToggled);
    for (QSlider *slider : {m_mic, m_speaker}) {
        connect(slider, &QSlider::valueChanged, this, [this, slider](int) {
            if (m_syncing) return;
            emit changed(m_mic->value(), m_speaker->value());
            if (!slider->isSliderDown()) emit committed(); // keyboard/wheel step
        });
        connect(slider, &QSlider::sliderReleased, this, &AudioLevelsPanel::committed);
    }
}

void AudioLevelsPanel::buildBoxes() {
    auto *micBox = new QGroupBox("Microphone");
    m_mic = makeSlider(micBox, "Microphone", m_micLevel);
    auto *speakerBox = new QGroupBox("Speaker");
    auto *speakerExtras = new QWidget;
    auto *extrasRow = new QHBoxLayout(speakerExtras);
    extrasRow->setContentsMargins(0, 0, 0, 0);
    extrasRow->addWidget(m_autoLevel);
    extrasRow->addWidget(m_record);
    m_speaker = makeSlider(speakerBox, "Speaker", m_speakerLevel, speakerExtras);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(micBox);
    layout->addWidget(speakerBox);
}

void AudioLevelsPanel::buildStrip() {
    // One row per direction: what it is, then the slider with its gain in
    // dB beside it, over the level meter.
    auto makeRow = [](const QString &what, const QString &iconName, QProgressBar *meter, QSlider **sliderOut) {
        auto *slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, 100);
        slider->setValue(50);
        auto *gain = new QLabel;
        gain->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        gain->setMinimumWidth(QFontMetrics(gain->font()).horizontalAdvance("+12 dB") + 6);
        auto showGain = [slider, gain, what](int v) {
            float g = sliderToGain(v);
            gain->setText(g <= 0.0f ? QString("mute") : QString("%1 dB").arg(20.0 * std::log10(g), 0, 'f', 0));
            if (gain->text() == "-0 dB") gain->setText("0 dB");
            slider->setToolTip(volumeTooltip(what, v) + " (50 is unchanged, 100 is +12 dB, 0 mutes)");
        };
        showGain(50);
        QObject::connect(slider, &QSlider::valueChanged, gain, showGain);

        auto *name = new QLabel;
        QIcon icon = QIcon::fromTheme(iconName);
        if (icon.isNull()) {
            // Both rows' names the same width, so the sliders line up.
            name->setText(what);
            name->setMinimumWidth(QFontMetrics(name->font()).horizontalAdvance("Microphone") + 4);
        } else {
            int size = QFontMetrics(name->font()).height() * 3 / 2;
            name->setPixmap(icon.pixmap(size, size));
            name->setToolTip(what);
        }

        auto *sliderRow = new QHBoxLayout;
        sliderRow->setSpacing(6);
        sliderRow->addWidget(slider, 1);
        sliderRow->addWidget(gain);
        auto *column = new QVBoxLayout;
        column->setSpacing(3);
        column->addLayout(sliderRow);
        column->addWidget(meter);
        auto *row = new QHBoxLayout;
        row->setSpacing(10);
        row->addWidget(name);
        row->addLayout(column, 1);
        *sliderOut = slider;
        return row;
    };

    auto *levels = new QVBoxLayout;
    levels->setSpacing(10);
    levels->addLayout(makeRow("Microphone", "audio-input-microphone", m_micLevel, &m_mic));
    levels->addLayout(makeRow("Speaker", "audio-volume-high", m_speakerLevel, &m_speaker));

    auto *divider = new QFrame;
    divider->setFrameShape(QFrame::VLine);
    divider->setFrameShadow(QFrame::Sunken);

    auto *extras = new QVBoxLayout;
    extras->setSpacing(10);
    extras->addWidget(m_autoLevel);
    extras->addWidget(m_record);

    auto *frame = new QFrame;
    frame->setObjectName("levelsStrip");
    frame->setStyleSheet(theme::dark() ? "QFrame#levelsStrip { background-color: rgba(255,255,255,14); border-radius: 10px; }"
                                       : "QFrame#levelsStrip { background-color: rgba(0,0,0,18); border-radius: 10px; }");
    auto *row = new QHBoxLayout(frame);
    row->setContentsMargins(12, 10, 12, 10);
    row->setSpacing(16);
    row->addLayout(levels, 1);
    row->addWidget(divider);
    row->addLayout(extras);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(frame);
}

void AudioLevelsPanel::setVolumes(int mic, int speaker) {
    // Not re-emitted, so the other pages' echo doesn't bounce back; the
    // sliders' own tooltip and dB label still follow.
    m_syncing = true;
    m_mic->setValue(mic);
    m_speaker->setValue(speaker);
    m_syncing = false;
}

void AudioLevelsPanel::setRecordEnabled(bool enabled) { m_record->setEnabled(enabled); }

void AudioLevelsPanel::setAutoLevel(bool on) {
    QSignalBlocker block(m_autoLevel);
    m_autoLevel->setChecked(on);
}

void AudioLevelsPanel::setRecording(bool recording) {
    QSignalBlocker block(m_record);
    m_record->setChecked(recording);
}

void AudioLevelsPanel::updateLevels(int mic, int speaker) {
    constexpr int kFall = 4; // points per call -- ~200/s at the tabs' 50ms poll
    m_micLevel->setValue(qMax(mic, m_micLevel->value() - kFall));
    m_speakerLevel->setValue(qMax(speaker, m_speakerLevel->value() - kFall));
}
