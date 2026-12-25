#pragma once

// DMR tab: connect to a Homebrew/MMDVM master (BrandMeister or otherwise)
// using the DMR ID/password/server/color code from Settings, pick a
// talkgroup per-transmission (DMR has no per-connection "reflector" the
// way D-Star does -- see the project's protocol-roadmap notes on why
// RPTO/static TG assignment was skipped in favor of this), and PTT/last-
// heard controls mirroring DStarTab's shape. The talkgroup combo can also
// address a Private (unit-to-unit) call to another DMR ID instead of a
// Group call to a talkgroup -- some network features require it, e.g.
// BrandMeister's Parrot echo test (ID 9990) only responds to a genuine
// Private call. Owns its own live session
// (ThumbDV + ALSA + DmrClient, and dmr_audio's capture/playback threads)
// independently of DStarTab's -- the two are never expected to be
// connected at once (one physical ThumbDV), but nothing here assumes
// that beyond both trying to open the same device path.

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include <QHash>

#include "alsa_audio.h"
#include "dmr_audio.h"
#include "dmr_client.h"
#include "dmr_rewind.h"
#include "dmr_transport.h"
#include "dvcontroller.h"
#include "protocoltab.h"
#include "settings.h"

class AudioLevelsPanel;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTableWidget;
class TalkgroupListModel;

class DmrTab : public ProtocolTab {
    Q_OBJECT
public:
    explicit DmrTab(const GuiSettings &settings, QWidget *parent = nullptr);

    // Also rebuilds the network combo, since which networks are configured
    // may have just changed.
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

signals:
    // The user picked a different network in the combo -- MainWindow saves
    // it as the one to start on next time.
    void networkChanged(const QString &network);

private:
    void onConnectClicked();

    void startConnect();
    void connectWorker(GuiSettings settings, QString network);
    void onConnectFinished(bool ok, QString error);

    void startDisconnect();
    void disconnectWorker();
    void onDisconnectFinished();

    void onHeaderReceived(uint32_t srcId, uint32_t dstId);
    void addLastHeardEntry(uint32_t srcId, uint32_t dstId);

    // "CALLSIGN (id)" for a heard srcId, or just "id" if it's not (yet) in
    // m_dmrIdDirectory -- there's no callsign anywhere in the Homebrew
    // wire protocol itself, see dmriddirectory.h.
    QString displayCallsign(uint32_t dmrId) const;

    // "id — Name" for a heard dstId, using the same directory the
    // talkgroup combo's own entries come from, or just "id" if it's not
    // listed there (private-call target IDs, or an unlisted talkgroup).
    QString displayTalkgroup(uint32_t dstId) const;

    void setBusy(bool busy, const QString &status);
    void setConnected(bool connected, const QString &status);
    // Polled with the level meters: while connected, flags a ThumbDV that
    // has stopped answering (e.g. an AMBEServer that went deaf) on the
    // status line, and clears it once it answers again.
    void updateVocoderStatus();
    void updatePttButtonEnabled();

    // Records the last-transmitted target (id 0 = none) and refreshes the
    // label (which shows 0 and 4000 as "None") and the Add-to-favourites
    // button (enabled for 4000 too, so it can be saved as a favourite).
    void setActiveSubscription(uint32_t id, bool privateCall);
    void updateAddFavouriteEnabled();
    bool isFavourite(uint32_t id, bool privateCall) const;
    void addFavouriteItem(uint32_t id, bool privateCall, bool monitor = false);
    void removeFavouriteItem(QListWidgetItem *item);
    void selectFavourite(uint32_t id, bool privateCall);
    void loadFavourites();
    void saveFavourites() const;

    // Scan (BrandMeister only): listen to every favourite ticked "monitor"
    // at once, with PTT disabled -- BrandMeister passes one call at a time
    // per session across subscriptions (measured), so whichever call it
    // picks plays. Leaving scan unsubscribes them and puts the talkgroup of
    // the last call heard (or one double-clicked in Last Heard) in the
    // talkgroup box, subscribed, ready to reply -- or, if no call came in on
    // a scanned talkgroup, restores whatever was subscribed before the scan
    // (nothing, if nothing was). Kept a separate mode rather
    // than scanning around a QSO: while scanning, BrandMeister could pass
    // another talkgroup's call over your QSO partner's reply.
    std::vector<uint32_t> monitoredTalkgroups() const;
    void startScan();
    // talkgroup 0: back to the subscription from before the scan.
    void stopScanOn(uint32_t talkgroup);
    void updateScanButtonEnabled();

    // A network is usable once its server and password (and the shared DMR
    // ID) are filled in. The combo lists only those, so a user can run just
    // one network -- or none, which leaves Connect disabled.
    bool networkConfigured(const QString &network) const;
    void rebuildNetworkCombo();
    // Switches everything network-specific: favourites list, whether
    // private calls exist, the talkgroup hint text. Ids are "brandmeister",
    // "tgif", or empty when nothing is configured.
    void applyNetwork(const QString &network);
    void updateConnectEnabled();
    void updateTalkgroupPlaceholder();

    // Extracts the leading run of digits from the talkgroup combo's
    // current text -- unlike DStarTab's reflector combo, any positive
    // integer is a legal talkgroup whether or not it's a row in the
    // directory, so this works equally for a picked row ("91 — World-
    // wide") and a number typed free-form that matches nothing listed.
    // Returns 0 if there's no leading digit yet (still mid-search).
    uint32_t currentTalkgroupId() const;

    // Open DMR Terminal only (no-op otherwise, incl. while disconnected):
    // (re)subscribes to whatever the talkgroup combo / Private call
    // checkbox currently say, so RX actually follows the UI -- see
    // m_rewindClient's comment for why Homebrew doesn't need this.
    // Subscriptions are additive on the wire (confirmed live -- switching
    // talkgroup without unsubscribing the old one means hearing both), so
    // this also unsubscribes m_subscribedTalkgroup/m_subscribedPrivate
    // first when they're about to change. Deliberately NOT triggered by
    // typing in the combo (even debounced) -- the same field is also used
    // to type an arbitrary DMR ID for a private call, so there's no way
    // to tell "still typing" from "done", and no list to validate a
    // private-call target against. Only called from an explicit user
    // action: PTT-down.
    void resubscribeIfOpenTerminal();
    // Drops the current Open DMR Terminal subscription (if any) and
    // resets "Current subscription" to None.
    void unsubscribeCurrent();
    void updateUnsubscribeButtonEnabled();

    GuiSettings m_settings;

    QComboBox *m_networkCombo;
    QString m_network;          // what the combo currently selects
    QString m_connectedNetwork; // what the live session (or the connect in flight) is on
    QComboBox *m_talkgroupCombo;
    TalkgroupListModel *m_talkgroupModel;
    // When checked, the talkgroup combo's value is sent as a DMR ID for a
    // Private (unit-to-unit) call instead of a Group call to a talkgroup --
    // some network features (e.g. BrandMeister's Parrot echo test, ID
    // 9990) only respond to a genuine Private call.
    QCheckBox *m_privateCallCheck;
    QPushButton *m_connectButton;
    QPushButton *m_pttButton;
    QLabel *m_statusLabel;
    // BrandMeister has no persistent "connected to TG X" state -- the
    // login is to the master, not a talkgroup, and (per the project's
    // protocol-roadmap notes on skipping RPTO) it only relays a
    // talkgroup's traffic to you after you've transmitted to it, the same
    // "last used TG" convention real hotspots use. So your last-
    // transmitted TG is effectively your current one for RX too; this
    // label shows it, since it's otherwise invisible once PTT is released
    // and the combo box may have since been edited to something else.
    QLabel *m_activeTalkgroupLabel;
    QTableWidget *m_lastHeardTable;
    // The target shown in the "Current subscription" label (GUI thread
    // only): what the last transmission went to. 0 = none.
    uint32_t m_activeId = 0;
    bool m_activePrivate = false;
    // Open DMR Terminal only -- stops receiving the current subscription
    // (there's no such thing on Homebrew, where TG 4000 does that job).
    // Enabled only while there's actually something subscribed.
    QPushButton *m_unsubscribeButton;
    QPushButton *m_addFavouriteButton;
    QPushButton *m_scanButton = nullptr;
    bool m_scanning = false;
    std::vector<uint32_t> m_scanSubscribed;  // what startScan() subscribed to
    // The last call heard during this scan on a scanned talkgroup (0 =
    // none yet) -- not a private call to us, or a call from before the
    // scan, which Scan off would otherwise land on.
    uint32_t m_lastHeardTalkgroup = 0;
    // What was subscribed when the scan started, restored if it ends with
    // no call heard.
    uint32_t m_preScanTalkgroup = 0;
    bool m_preScanPrivate = false;
    QListWidget *m_favouritesList;
    AudioLevelsPanel *m_audioLevels;
    // Fetched once in the background at construction (see
    // dmriddirectory.h) -- read-only after that fetch completes, so safe
    // to read directly from the GUI thread without locking.
    QHash<uint32_t, QString> m_dmrIdDirectory;

    // Live session state -- only meaningful while m_connected. m_client
    // is either a DmrClient (Homebrew) or a RewindClient (Open DMR
    // Terminal, for BrandMeister; Homebrew for TGIF), chosen at connect time by the selected network --
    // everything below uses it through the shared DmrTransport
    // interface. m_rewindClient aliases the same object, non-owning,
    // only when it's actually a RewindClient -- Open DMR Terminal needs
    // an explicit subscribe() call for RX (unlike Homebrew, which
    // relays whatever you last transmitted to with no separate
    // subscription step), which isn't and shouldn't be part of the
    // shared interface, so this is how the GUI reaches it when relevant.
    std::unique_ptr<SerialDV::DVController> m_dv;
    // All encoding and decoding goes through this while connected (see
    // vocoder_pipeline.h); declared after m_dv so it's destroyed first.
    std::unique_ptr<audio::VocoderPipeline> m_vocoder;
    audio::AlsaPcm m_capture, m_playback;
    std::unique_ptr<dmr::DmrTransport> m_client;
    dmr::rewind::RewindClient *m_rewindClient = nullptr;
    // What m_rewindClient is currently subscribed to, so
    // resubscribeIfOpenTerminal() can unsubscribe it before subscribing
    // to something new -- GUI-thread-only (set by resubscribeIfOpenTerminal()
    // at PTT-down, cleared by unsubscribeCurrent() and on disconnect).
    uint32_t m_subscribedTalkgroup = 0;
    bool m_subscribedPrivate = false;
    audio::PcmQueue m_rxQueue;
    std::thread m_captureThread, m_playbackThread, m_networkThread;
    std::thread m_worker; // the in-flight connect/disconnect sequence, if any
    std::atomic<bool> m_pttActive{false};
    // Read by the capture thread once per transmission (at the PTT-down
    // edge) via a lambda closing over this -- kept as an atomic, updated
    // from currentTalkgroupId() on every GUI-thread text change, rather
    // than calling currentTalkgroupId() (which touches the combo box)
    // directly from that thread, since QWidget isn't safe to touch off
    // the GUI thread.
    std::atomic<uint32_t> m_talkgroup{0};
    std::atomic<bool> m_privateCall{false};
    bool m_connected = false;
    bool m_busy = false;
    // The status text setConnected(true) showed, to restore once the
    // ThumbDV answers again, and whether it's currently flagged as down.
    QString m_connectedStatus;
    bool m_vocoderDown = false;
};
