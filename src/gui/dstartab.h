#pragma once

// D-Star page, in the transceiver layout (see transceiver.h): on the left
// the mode switch, reflector and module pickers, Connect and favourites;
// on the right the display with Last Heard beside it, then PTT and the
// levels strip. Searchable reflector picker (an editable combo box with a
// QCompleter, rather than a separate search box + list -- typing filters a
// popup of matches, picking one collapses it back down), target module
// select, connect/disconnect toggle, and a sending/receiving toggle driven
// by either the PTT button or the space bar (routed here by MainWindow's
// event filter, via the ProtocolTab interface). Owns the live session
// (ThumbDV + ALSA + DextraClient, and the capture/playback/network
// threads dextra_audio/dextra_client already define) for exactly one
// connection at a time -- the same shape as dextra_test's live mode, just
// driven by GUI events instead of argv and a blocking main().
//
// Extracted from what used to be all of MainWindow, once DMR support
// needed a second, structurally different tab (see DmrTab) alongside this
// one -- see ProtocolTab for the interface MainWindow now hosts both
// through.

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

#include "dextra_audio.h"
#include "dextra_client.h"
#include "dvcontroller.h"
#include "protocoltab.h"
#include "settings.h"
#include "transceiver.h"

class AudioLevelsPanel;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class ReflectorListModel;

class DStarTab : public ProtocolTab {
    Q_OBJECT
public:
    explicit DStarTab(const GuiSettings &settings, QWidget *parent = nullptr);

    void applySettings(const GuiSettings &settings);

    QPushButton *pttButton() const override { return m_pttButton; }
    QPushButton *connectButton() const override { return m_connectButton; }
    QWidget *spaceExemptFocusWidget() const override;
    bool isActiveOrBusy() const override { return m_connected || m_busy; }
    void joinWorker() override {
        if (m_worker.joinable()) m_worker.join();
    }
    void stopSessionBlocking() override;
    void setVolumes(int mic, int speaker) override;
    void setAutoLevel(bool on) override;

private:
    // The model row picked or typed, -1 if none -- see the .cpp.
    int selectedRow() const;
    QString selectedHost() const;
    QString selectedReflectorName() const;
    bool selectedIsDPlus() const;
    // The module picked: 'A'..'Z', '*' for all modules (DPlus only), 0 if
    // none (or all, with a DExtra reflector selected).
    char selectedModule() const;
    // Greys out "All modules" unless a DPlus reflector/gateway is selected.
    void updateModuleChoices();
    void onConnectClicked();
    std::function<void(const short *)> rxSink();

    void startConnect();
    void connectWorker(QString host, QString reflectorName, bool isDPlus, char targetModule, GuiSettings settings);
    // DExtra or DPlus specifics of connectWorker: create and link m_client.
    // Returns an error message, empty on success; *note gets anything the
    // status line should add (a read-only login).
    QString connectDExtra(const QString &host, char targetModule, const GuiSettings &settings);
    QString connectDPlus(QString host, const QString &reflectorName, char targetModule, const GuiSettings &settings,
                         QString *note, bool *txAllowed);
    void onConnectFinished(bool ok, QString error, QString reflectorName, char targetModule, QString note,
                           bool txAllowed);
    void onHeaderReceived(dextra::DStarHeader header);
    // Fills in the message of that header's header-box display and Last
    // Heard row, if they're still that transmission's.
    void onTxMessageReceived(dextra::DStarHeader header, QString message);
    void addLastHeardEntry(const dextra::DStarHeader &header);

    void startDisconnect();
    void disconnectWorker();
    void onDisconnectFinished();

    void setBusy(bool busy, const QString &status, DisplayPanel::Status kind = DisplayPanel::Status::Busy);
    void setConnected(bool connected, const QString &status, DisplayPanel::Status kind = DisplayPanel::Status::Idle);
    // The display's Reflector line: what's linked while connected,
    // otherwise what's picked (dimmed).
    void updateLinkText();
    // Clears the display's header fields to dashes.
    void clearHeaderFields();
    // Polled with the level meters: the RX lamp goes out half a second
    // after the over's last frame (or 3 s after a header with no audio).
    void updateReceiving();
    // The caption under the favourites (reflector list problems).
    void setListStatus(const QString &text);
    // Polled with the level meters: while connected, flags a ThumbDV that
    // has stopped answering (e.g. an AMBEServer that went deaf) on the
    // status line, and clears it once it answers again.
    void updateVocoderStatus();
    void updateConnectButtonEnabled();

    // Favourites are reflector+module pairs, e.g. "XLX307" module "B".
    // Adding takes whatever's currently selected (valid reflector and a
    // real module); picking one loads both back into the combos, same as
    // choosing them by hand. Persisted to dstar_favourites.json, so they
    // survive restarts; removed via right-click or the Delete key.
    void updateFavouriteStar();
    bool isFavourite(const QString &reflectorName, char module) const;
    void addFavouriteItem(const QString &reflectorName, char module);
    void removeFavouriteItem(QListWidgetItem *item);
    void selectFavourite(const QString &reflectorName, char module);
    void loadFavourites();
    void saveFavourites() const;

    GuiSettings m_settings;

    QComboBox *m_reflectorCombo;
    // The reflector selected when the list began refreshing, to select again.
    QString m_pickBeforeReset;
    bool m_pickBeforeResetDPlus = false;
    bool m_restoringPick = false;
    ReflectorListModel *m_model;
    QComboBox *m_targetModule;
    AudioLevelsPanel *m_audioLevels;
    FavouriteStar *m_favouriteStar = nullptr;
    QListWidget *m_favouritesList = nullptr;
    // The list, or a hint in its place while it's empty.
    QStackedWidget *m_favouritesStack = nullptr;
    QLabel *m_listStatus;
    ConnectButton *m_connectButton;
    QPushButton *m_pttButton;
    DisplayPanel *m_display = nullptr;
    QLabel *m_linkLabel = nullptr;
    QLabel *m_timeLabel;
    QLabel *m_rpt1Label;
    QLabel *m_rpt2Label;
    QLabel *m_urCallLabel;
    QLabel *m_myCallLabel;
    QLabel *m_myCall2Label;
    QLabel *m_txMessageLabel;
    QTableWidget *m_lastHeardTable;

    // Which reflector/module m_lastHeardTable's entries are attributed to
    // -- set once per successful connect, since a session is only ever
    // linked to one reflector+module at a time, so every station heard
    // during it was necessarily heard via that same one.
    QString m_connectedReflectorName;
    char m_connectedModule = 0; // '*' for all modules (DPlus)
    bool m_connectedDPlus = false;
    // False for a DPlus session on all modules or with a read-only login.
    bool m_txAllowed = true;
    // Set when the network thread ended the session, not the user.
    bool m_lostConnection = false;

    // Live session state -- only meaningful while m_connected.
    std::unique_ptr<SerialDV::DVController> m_dv;
    // All encoding and decoding goes through this while connected (see
    // vocoder_pipeline.h); declared after m_dv so it's destroyed first.
    std::unique_ptr<audio::VocoderPipeline> m_vocoder;
    audio::AlsaPcm m_capture, m_playback;
    std::unique_ptr<dstar::DStarTransport> m_client; // DextraClient or DPlusClient
    audio::PcmQueue m_rxQueue;
    std::thread m_captureThread, m_playbackThread, m_networkThread;
    std::thread m_worker; // the in-flight connect/disconnect sequence, if any
    std::atomic<bool> m_pttActive{false};
    RxActivity m_rx; // the RX lamp
    bool m_connected = false;
    bool m_busy = false;
    // The status text setConnected(true) showed, to restore once the
    // ThumbDV answers again, and whether it's currently flagged as down.
    QString m_connectedStatus;
    bool m_vocoderDown = false;
};
