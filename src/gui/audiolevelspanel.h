#pragma once

// Mic and speaker volume sliders, shown at the bottom of both protocol
// tabs so they can be adjusted while communicating, plus a Record toggle
// in the Speaker box for recording what's heard. Layout follows the
// author's pttUSB project (a "Microphone" and a "Speaker" group box, each
// a "Volume" label over a 0..100 slider), minus its test buttons -- the
// Settings dialog already has those. Purely the widget: the owning tab
// applies the values (see DStarTab/DmrTab::applyVolumes), and MainWindow
// keeps the two tabs' panels in sync and saves them.

#include <QWidget>

class QCheckBox;
class QProgressBar;
class QPushButton;
class QSlider;

class AudioLevelsPanel : public QWidget {
    Q_OBJECT
public:
    // Boxes: a Microphone and a Speaker group box, stacked (the DMR and
    // YSF pages' left column). Strip: the transceiver layout's bar under
    // PTT -- both sliders with their meters on the left, Auto level and
    // Record on the right.
    enum class Style { Boxes, Strip };
    explicit AudioLevelsPanel(Style style = Style::Boxes, QWidget *parent = nullptr);

    // Moves the sliders without emitting anything -- for syncing from the
    // other tab or from saved settings, where echoing the change back
    // would just loop.
    void setVolumes(int mic, int speaker);

    // Feeds the level meters (0..100 peaks, after gain) -- meant to be
    // called at a steady rate (the tabs poll every 50ms). VU-style: rises
    // instantly, falls a few points per call, so a brief peak is visible.
    void updateLevels(int mic, int speaker);

    // Record is only usable while connected; setRecording() moves the
    // toggle without emitting recordToggled(), e.g. when a disconnect
    // stops the recording, or starting it failed.
    void setRecordEnabled(bool enabled);
    void setRecording(bool recording);
    // Moves the Auto level box without emitting autoLevelToggled().
    void setAutoLevel(bool on);

signals:
    // Every change, including while a slider is being dragged.
    void changed(int mic, int speaker);
    // A change has settled (slider released, or a keyboard/wheel step) --
    // the point at which to save, so dragging doesn't write the settings
    // file on every pixel.
    void committed();
    // The Record toggle was switched on or off by the user.
    void recordToggled(bool on);
    // The Auto level box was ticked or unticked by the user.
    void autoLevelToggled(bool on);

private:
    QSlider *m_mic;
    QSlider *m_speaker;
    QProgressBar *m_micLevel;
    QProgressBar *m_speakerLevel;
    QPushButton *m_record;
    QCheckBox *m_autoLevel;
    bool m_syncing = false; // in setVolumes()

    void buildBoxes();
    void buildStrip();
};
