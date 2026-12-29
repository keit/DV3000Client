#include "mainwindow.h"

#include "theme.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "dmrtab.h"
#include "dstartab.h"
#include "ysftab.h"
#include <utility>

#include "filelogging.h"
#include "protocoltab.h"
#include "settingsdialog.h"
#include "transceiver.h"

namespace {
// The Getting Started page's FTDI latency section, which says which
// machine needs the udev rule for each setup.
const char *kLatencyHelpUrl = "https://keit.github.io/DV3000Client/getting-started.html#ftdi-latency-timer";
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    m_settings = GuiSettings::load();

    setWindowTitle("DV3000 Client");

    // Brushed-metal-style background, independently chosen (not sampled
    // from any other app) -- scoped to the QMainWindow selector only, so
    // it paints just the window's own background and doesn't cascade into
    // child widgets' native styling (each tab's own status colors
    // included). The focus rules below are separate, explicit type
    // selectors (QPushButton:focus etc.), so they're similarly scoped --
    // only widgets of those exact types get the thicker border, nothing
    // else picks up stray styling from this. A plain native focus
    // rectangle is easy to miss at a glance (especially tabbing through
    // with the window not front-of-mind); a solid colored border is much
    // harder not to notice.
    setStyleSheet(theme::windowBackground() +
                  "QPushButton:focus, QComboBox:focus, QLineEdit:focus {"
                  "  border: 3px solid #2195f3;"
                  "}");

    menuBar()->setStyleSheet(theme::menuBarBackground());
    auto *fileMenu = menuBar()->addMenu("&File");
    m_settingsAction = fileMenu->addAction("&Settings...", this, &MainWindow::openSettings);
    m_settingsAction->setShortcut(QKeySequence::Preferences);
    fileMenu->addAction("Open &Recordings Folder", this, [] {
        // The Record buttons' files (see ProtocolTab::startRecording).
        QDir().mkpath(ProtocolTab::recordingsFolder());
        QDesktopServices::openUrl(QUrl::fromLocalFile(ProtocolTab::recordingsFolder()));
    });
    fileMenu->addSeparator();
    fileMenu->addAction("&Quit", QKeySequence::Quit, this, &QWidget::close);

    auto *helpMenu = menuBar()->addMenu("&Help");
    helpMenu->addAction("&Log File Location...", [this] {
        QMessageBox::information(this, "Log File Location", logFilePath());
    });
    helpMenu->addSeparator();
    helpMenu->addAction("&About DV3K Client...", [this] {
        QMessageBox::about(this, "About DV3K Client",
                           QString("<h3>DV3K Client</h3>"
                                   "<p>Version %1</p>"
                                   "<p>D-Star, DMR and YSF client for the ThumbDV (AMBE-3000).</p>"
                                   "<p>Copyright &copy; 2026 ZL2MIM</p>"
                                   "<p>Licensed under the GNU General Public License v3.<br>"
                                   "<a href=\"https://github.com/keit/DV3000Client\">"
                                   "github.com/keit/DV3000Client</a></p>")
                               .arg(QApplication::applicationVersion()));
    });

    m_dstarTab = new DStarTab(m_settings);
    m_dmrTab = new DmrTab(m_settings);
    m_ysfTab = new YsfTab(m_settings);
    m_protocolTabs = {m_dstarTab, m_dmrTab, m_ysfTab};
    for (ProtocolTab *tab : m_protocolTabs) {
        connect(tab, &ProtocolTab::stateChanged, this, &MainWindow::updateSettingsActionEnabled);
        connect(tab, &ProtocolTab::thumbdvLatencyChecked, this, &MainWindow::onThumbdvLatencyChecked);
        connect(tab, &ProtocolTab::thumbdvSlowChanged, this, &MainWindow::onThumbdvSlowChanged);
        connect(tab, &ProtocolTab::vocoderSharedChanged, this, &MainWindow::onVocoderSharedChanged);
    }

    // Volume sliders live on every tab but are one setting: moving one
    // tab's updates the others and the saved settings (written once the
    // slider settles, not on every step). Applied to the tabs up front so
    // the saved levels are in effect from the first connect.
    for (ProtocolTab *tab : m_protocolTabs) {
        connect(tab, &ProtocolTab::volumesChanged, this, [this, tab](int mic, int speaker) {
            m_settings.micVolume = mic;
            m_settings.speakerVolume = speaker;
            for (ProtocolTab *other : m_protocolTabs)
                if (other != tab) other->setVolumes(mic, speaker);
        });
        connect(tab, &ProtocolTab::volumesCommitted, this, [this] { m_settings.save(); });
        tab->setVolumes(m_settings.micVolume, m_settings.speakerVolume);
        // The Auto level box works the same way, saved on every change.
        connect(tab, &ProtocolTab::autoLevelChanged, this, [this, tab](bool on) {
            m_settings.autoLevel = on;
            for (ProtocolTab *other : m_protocolTabs)
                if (other != tab) other->setAutoLevel(on);
            m_settings.save();
        });
        tab->setAutoLevel(m_settings.autoLevel);
    }

    connect(m_dmrTab, &DmrTab::settingsRequested, this, &MainWindow::openSettings);

    // Remember which network the DMR tab was on, to start there next time.
    connect(m_dmrTab, &DmrTab::networkChanged, this, [this](const QString &network) {
        if (network.isEmpty()) return;
        m_settings.dmrNetwork = network;
        m_settings.save();
    });

    m_pages = new QStackedWidget;
    m_pages->addWidget(m_dstarTab);
    m_pages->addWidget(m_dmrTab);
    m_pages->addWidget(m_ysfTab);

    m_modeSwitch = new ModeSwitch;
    connect(m_modeSwitch, &ModeSwitch::modeChanged, this, [this](const QString &mode) {
        showMode(mode);
        m_settings.mode = mode;
        m_settings.save();
    });
    showMode(m_settings.mode);

    // Deliberately loud (unlike the per-tab status lines): a slow latency
    // timer doesn't stop anything working, it just makes the audio choppy,
    // which is easy to blame on the network or the reflector instead.
    auto makeBanner = [] {
        auto *banner = new QLabel;
        banner->setWordWrap(true);
        banner->setTextFormat(Qt::RichText);
        banner->setOpenExternalLinks(true);
        banner->setStyleSheet("QLabel { background-color: #ffd54f; color: #3e2700;"
                              "  border: 2px solid #f57c00; border-radius: 4px; padding: 8px; }");
        banner->hide();
        return banner;
    };
    m_latencyBanner = makeBanner();
    m_slowBanner = makeBanner();
    m_sharedBanner = makeBanner();

    auto *central = new QWidget;
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_latencyBanner);
    layout->addWidget(m_slowBanner);
    layout->addWidget(m_sharedBanner);
    layout->addWidget(m_pages);
    setCentralWidget(central);
    resize(1120, 680);

    qApp->installEventFilter(this);
    updateSettingsActionEnabled();
}

MainWindow::~MainWindow() {
    qApp->removeEventFilter(this);
}

ProtocolTab *MainWindow::currentProtocolTab() const {
    return qobject_cast<ProtocolTab *>(m_pages->currentWidget());
}

void MainWindow::showMode(const QString &mode) {
    auto *from = currentProtocolTab();
    ProtocolTab *to = mode == "dmr" ? static_cast<ProtocolTab *>(m_dmrTab)
                      : mode == "ysf" ? static_cast<ProtocolTab *>(m_ysfTab)
                                      : static_cast<ProtocolTab *>(m_dstarTab);
    m_modeSwitch->setMode(mode == "dmr" || mode == "ysf" ? mode : "dstar");
    m_pages->setCurrentWidget(to);
    // The one mode switch moves to the top of the showing page's controls.
    if (QVBoxLayout *slot = to->modeSwitchSlot()) {
        slot->addWidget(m_modeSwitch);
        m_modeSwitch->show();
    }
    // Keep the left/right border in the same place on pages that share a
    // layout: the page being shown takes the width the one being left had
    // (which reflects wherever the user dragged it). Deferred a tick --
    // the page being revealed hasn't been laid out at its real size yet,
    // so its splitter can't take a width until it has. Pages without one
    // (the D-Star page's transceiver layout) report 0.
    if (!from || from == to) return;
    int width = from->leftPaneWidth();
    if (width <= 0) return;
    QTimer::singleShot(0, to, [to, width] { to->setLeftPaneWidth(width); });
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
        auto *ke = static_cast<QKeyEvent *>(event);
        // Space toggles PTT on whichever page is showing, except:
        // while actually typing in that tab's search/entry field, where it
        // needs to type a literal space; and while that tab's Connect/
        // Disconnect button has focus, where it should do what a focused
        // QPushButton normally does on Space -- activate it -- rather than
        // have that get swallowed for PTT before it ever gets there. Only
        // the press toggles -- the release is still swallowed (returning
        // true for both) so it can't leak through as e.g. activating
        // whatever widget happens to have focus.
        // Being an application-wide filter, this would otherwise also
        // intercept space bar inside any modal dialog on top of the main
        // window (Settings, a QMessageBox, ...) -- e.g. typing a space
        // into a Settings field would get swallowed as a PTT toggle for
        // whichever tab is still sitting behind it, instead of reaching
        // the field at all. Skip entirely whenever a modal is active;
        // this shortcut only makes sense when the main window itself
        // actually has the user's attention.
        ProtocolTab *tab = currentProtocolTab();
        if (tab && !QApplication::activeModalWidget() && ke->key() == Qt::Key_Space && !ke->isAutoRepeat() &&
            qApp->focusWidget() != tab->spaceExemptFocusWidget() && qApp->focusWidget() != tab->connectButton()) {
            if (event->type() == QEvent::KeyPress && tab->pttButton()->isEnabled()) tab->pttButton()->toggle();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::closeEvent(QCloseEvent *event) {
    // Wait out any in-flight connect/disconnect before touching either
    // tab's session members -- see ProtocolTab::joinWorker's comment.
    for (ProtocolTab *tab : m_protocolTabs) tab->joinWorker();
    for (ProtocolTab *tab : m_protocolTabs) tab->stopSessionBlocking();
    QMainWindow::closeEvent(event);
}

void MainWindow::openSettings() {
    SettingsDialog dlg(m_settings, this);
    if (dlg.exec() == QDialog::Accepted) {
        m_settings = dlg.settings();
        m_settings.save();
        m_dstarTab->applySettings(m_settings);
        m_dmrTab->applySettings(m_settings);
        m_ysfTab->applySettings(m_settings);
    }
}

void MainWindow::onThumbdvLatencyChecked(bool ok, const QString &ttyName, int latencyMs) {
    if (ok) {
        m_latencyBanner->hide();
        return;
    }
    m_latencyBanner->setText(QString("<b>&#9888; ThumbDV latency timer is %1 ms (%2), it should be 1 ms.</b> "
                                     "Expect choppy or delayed audio until it's fixed. "
                                     "A one-time udev rule fixes it: "
                                     "<a href=\"%3\">see Getting Started</a>.")
                                 .arg(latencyMs)
                                 .arg(ttyName.toHtmlEscaped())
                                 .arg(kLatencyHelpUrl));
    m_latencyBanner->show();
}

void MainWindow::onThumbdvSlowChanged(bool slow, int roundTripMs, bool network) {
    if (!slow) {
        m_slowBanner->hide();
        return;
    }
    QString fix = network ? "On the machine running AMBEServer, set the ThumbDV's FTDI latency timer to 1 ms, "
                            "and on Wi-Fi turn off power saving on both machines: "
                          : "Check the ThumbDV's USB connection and FTDI latency timer: ";
    m_slowBanner->setText(QString("<b>&#9888; The ThumbDV can't keep up: its replies are taking about %1 ms.</b> "
                                  "Audio will break up. %2<a href=\"%3\">see Getting Started</a>.")
                              .arg(roundTripMs)
                              .arg(fix)
                              .arg(kLatencyHelpUrl));
    m_slowBanner->show();
}

void MainWindow::onVocoderSharedChanged(bool shared, bool network) {
    if (!shared) {
        m_sharedBanner->hide();
        return;
    }
    m_sharedBanner->setText(
        network ? QString("<b>&#9888; Another program seems to be using this AMBEServer:</b> replies are arriving for "
                          "requests this app didn't send, and audio will break up. An AMBEServer serves one client "
                          "at a time, and a connected DV3K Client counts even when idle: press Disconnect on the "
                          "other machine.")
                : QString("<b>&#9888; Another program seems to be using the ThumbDV:</b> replies are arriving for "
                          "requests this app didn't send, and audio will break up. Close the other program."));
    m_sharedBanner->show();
}

void MainWindow::updateSettingsActionEnabled() {
    bool busy = false;
    for (ProtocolTab *tab : m_protocolTabs) busy = busy || tab->isActiveOrBusy();
    m_settingsAction->setEnabled(!busy);
    m_modeSwitch->setLocked(busy);
}
