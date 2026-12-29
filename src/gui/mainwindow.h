#pragma once

// Main window: one page per protocol (D-Star, DMR, YSF -- see DStarTab,
// DmrTab and YsfTab) in a stack, picked by the mode switch at the top of
// the showing page's controls (locked while connected), plus the menu bar
// (Settings, shared by every page since they read the same GuiSettings;
// Quit; log file location) and the space-bar PTT shortcut, routed to the
// showing page via the ProtocolTab interface they all implement.

#include <QMainWindow>

#include "settings.h"

class QAction;
class QLabel;
class QStackedWidget;
class ModeSwitch;
class DStarTab;
class DmrTab;
class YsfTab;
class ProtocolTab;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void openSettings();
    void updateSettingsActionEnabled();
    ProtocolTab *currentProtocolTab() const;
    void onThumbdvLatencyChecked(bool ok, const QString &ttyName, int latencyMs);
    void onThumbdvSlowChanged(bool slow, int roundTripMs, bool network);
    void onVocoderSharedChanged(bool shared, bool network);

    GuiSettings m_settings;

    void showMode(const QString &mode);

    QStackedWidget *m_pages;
    ModeSwitch *m_modeSwitch;
    DStarTab *m_dstarTab;
    DmrTab *m_dmrTab;
    YsfTab *m_ysfTab;
    QList<ProtocolTab *> m_protocolTabs; // all of the above
    QAction *m_settingsAction;
    // Shown above the tabs while the ThumbDV's FTDI latency timer is still
    // above 1 ms after the app's own attempt to lower it -- i.e. exactly
    // when the Getting Started page's udev rule is needed.
    QLabel *m_latencyBanner;
    // Shown while the ThumbDV can't keep up with real-time audio
    // (ProtocolTab::checkThumbdvTiming()) -- e.g. an overloaded AMBEServer
    // host or a poor Wi-Fi link.
    QLabel *m_slowBanner;
    QLabel *m_sharedBanner;
};
