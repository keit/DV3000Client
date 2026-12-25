#include "dmrtab.h"

#include <algorithm>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTime>
#include <QVBoxLayout>

#include <cstdio>
#include <thread>

#include "audio_gain.h"
#include "audiolevelspanel.h"
#include "dmriddirectory.h"
#include "localcache.h"
#include "talkgrouplistmodel.h"
#include "theme.h"

namespace {
// Same palette as DStarTab -- kept as a separate copy rather than shared
// constants, since the two tabs are otherwise independent and this is the
// only thing they'd share.
const char *kConnectedButtonStyle = "background-color: #4CAF50; color: white;";
const char *kErrorButtonStyle = "background-color: #f44336; color: white;";
const char *kSendingButtonStyle = "background-color: #ff9800; color: white;";

constexpr int kFavouriteIdRole = Qt::UserRole;
constexpr int kFavouritePrivateRole = Qt::UserRole + 1;

// Talkgroup numbers mean different things on different networks, so each
// keeps its own list. BrandMeister's keeps the original file name, so
// favourites saved before TGIF existed are still there.
QString favouritesFilePath(const QString &network) {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(dir);
    return dir + (network == "tgif" ? "/dmr_favourites_tgif.json" : "/dmr_favourites.json");
}
} // namespace

DmrTab::DmrTab(const GuiSettings &settings, QWidget *parent) : ProtocolTab(parent), m_settings(settings) {
    m_talkgroupModel = new TalkgroupListModel(this);
    connect(m_talkgroupModel, &TalkgroupListModel::refreshFailed, this, [this](const QString &error) {
        m_statusLabel->setText("Talkgroup list: " + error + " (showing built-in list only)");
    });

    // Same editable-combo-with-completer pattern as DStarTab's reflector
    // picker: typing narrows a popup of matches (by number or name
    // substring -- "530" and "zealand" both find "5302 — ZL2 Regional"),
    // picking one fills the line edit. Unlike the reflector combo, a typed
    // value that matches nothing listed is still perfectly valid here (see
    // currentTalkgroupId()), so there's no equivalent of
    // hasValidReflectorSelection() gating anything.
    m_talkgroupCombo = new QComboBox;
    m_talkgroupCombo->setEditable(true);
    m_talkgroupCombo->setInsertPolicy(QComboBox::NoInsert);
    // Without this, the combo's width follows its content (QComboBox's
    // default AdjustToContentsOnFirstShow policy), which left the
    // DMR/Last-Heard splitter's left panel exactly at its minimum width --
    // no room to shrink left (it looked stuck, then snapped straight to
    // fully collapsed). A fixed contents-length keeps the combo's width
    // independent of what's in the directory.
    m_talkgroupCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_talkgroupCombo->setMinimumContentsLength(15);
    // setMinimumContentsLength() alone only bounds the combo's *preferred*
    // width -- under Qt's default sizing, a QComboBox's minimumSizeHint()
    // tracks that same preferred width 1:1 (no smaller floor exists on its
    // own), which is what left the splitter with zero slack to shrink into
    // in the first place. An explicit, genuinely small minimum width
    // overrides that and gives the splitter real room to shrink left (the
    // combo just clips/scrolls its text at small widths, same as any
    // shrunk QLineEdit).
    m_talkgroupCombo->setMinimumWidth(60);
    m_talkgroupCombo->setModel(m_talkgroupModel);
    m_talkgroupCombo->setCurrentIndex(-1);
    m_talkgroupCombo->lineEdit()->setPlaceholderText("Talkgroup, e.g. 91 (World-wide) or a number/name to search...");
    m_talkgroupCombo->setStyleSheet(theme::contentBackground("QComboBox QAbstractItemView"));

    // See ReflectorListModel's identical connection for why: QComboBox
    // resets currentIndex to row 0 on its own whenever its model resets,
    // which would otherwise silently "select" row 0 the moment the live
    // directory fetch replaces the static fallback rows.
    connect(m_talkgroupModel, &QAbstractItemModel::modelReset, this, [this] { m_talkgroupCombo->setCurrentIndex(-1); });

    auto *completer = new QCompleter(m_talkgroupModel, this);
    completer->setCompletionRole(Qt::DisplayRole);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->popup()->setStyleSheet(theme::contentBackground("QAbstractItemView"));
    m_talkgroupCombo->setCompleter(completer);

    connect(m_talkgroupCombo->lineEdit(), &QLineEdit::textChanged, this, [this] {
        m_talkgroup.store(currentTalkgroupId());
        updatePttButtonEnabled();
    });

    // Group vs Private call -- see the header comment on m_privateCallCheck.
    // When checked, the combo above is read as a target DMR ID instead of
    // a talkgroup; the placeholder text updates to make that clear.
    m_privateCallCheck = new QCheckBox("Private call");
    connect(m_privateCallCheck, &QCheckBox::toggled, this, [this](bool privateCall) {
        m_privateCall.store(privateCall);
        updateTalkgroupPlaceholder();
        // Deliberately not resubscribing here -- see resubscribeIfOpenTerminal().
    });

    m_connectButton = new QPushButton("Connect");
    connect(m_connectButton, &QPushButton::clicked, this, &DmrTab::onConnectClicked);

    // Toggle, not press-and-hold -- see DStarTab's identical PTT button
    // for the reasoning (a mouse button held down for a whole
    // transmission was awkward in practice).
    m_pttButton = new QPushButton("PTT to send");
    m_pttButton->setEnabled(false);
    m_pttButton->setCheckable(true);
    connect(m_pttButton, &QPushButton::toggled, this, [this](bool sending) {
        m_pttActive.store(sending);
        m_pttButton->setText(sending ? "Sending (click to stop)" : "PTT to send");
        m_pttButton->setStyleSheet(sending ? kSendingButtonStyle : "");
        // Captured here (GUI thread, at the exact moment PTT goes down)
        // rather than read back from the capture thread -- at this instant
        // the combo box's current value is exactly what captureThread is
        // about to read and use for this transmission (see m_talkgroup's
        // own comment on why the two threads don't share the widget
        // directly). Stays showing this after PTT releases -- see
        // m_activeTalkgroupLabel's comment for why that's the right
        // "current TG" to keep displayed.
        if (sending) {
            setActiveSubscription(currentTalkgroupId(), m_privateCall.load());
            // Open DMR Terminal only -- PTT is an explicit action, so
            // (unlike typing in the combo) it's a reasonable trigger to
            // also make sure RX follows whatever was just keyed up to.
            resubscribeIfOpenTerminal();
        }
    });

    m_statusLabel = new QLabel("Disconnected.");
    m_statusLabel->setStyleSheet(theme::statusLabelStyle());
    m_activeTalkgroupLabel = new QLabel("Current subscription: None");
    m_activeTalkgroupLabel->setStyleSheet(theme::subscriptionLabelStyle());
    // A QLabel's minimum width is its full text width, so a long status
    // ("Connected to 5051.master...") or subscription line would raise the
    // left panel's minimum and squeeze the splitter. Ignored lets these
    // clip instead of dictating the panel's width.
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_activeTalkgroupLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    // Scanning lists every talkgroup: wrap onto more lines rather than clip.
    m_activeTalkgroupLabel->setWordWrap(true);

    m_unsubscribeButton = new QPushButton("Unsubscribe");
    m_unsubscribeButton->setEnabled(false);
    m_unsubscribeButton->setFixedWidth(m_unsubscribeButton->sizeHint().width());
    connect(m_unsubscribeButton, &QPushButton::clicked, this, &DmrTab::unsubscribeCurrent);

    m_addFavouriteButton = new QPushButton("Add to favourites");
    m_addFavouriteButton->setEnabled(false);
    m_addFavouriteButton->setFixedWidth(m_addFavouriteButton->sizeHint().width());
    connect(m_addFavouriteButton, &QPushButton::clicked, this, [this] {
        addFavouriteItem(m_activeId, m_activePrivate);
        saveFavourites();
        updateAddFavouriteEnabled();
    });

    // Picking an entry loads it into the talkgroup combo (and the Private
    // call checkbox) so PTT uses it. itemClicked rather than currentItem
    // Changed so re-clicking the already-current entry still applies it.
    m_favouritesList = new QListWidget;
    m_favouritesList->setStyleSheet(theme::contentBackground("QListWidget"));
    auto applyFavourite = [this](QListWidgetItem *item) {
        selectFavourite(item->data(kFavouriteIdRole).toUInt(), item->data(kFavouritePrivateRole).toBool());
    };
    connect(m_favouritesList, &QListWidget::itemClicked, this, applyFavourite);
    // A monitor tick changed: saved, and while scanning followed at once.
    connect(m_favouritesList, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        if (!(item->flags() & Qt::ItemIsUserCheckable)) return;
        saveFavourites();
        uint32_t id = item->data(kFavouriteIdRole).toUInt();
        bool on = item->checkState() == Qt::Checked;
        if (m_scanning && m_rewindClient) {
            auto it = std::find(m_scanSubscribed.begin(), m_scanSubscribed.end(), id);
            if (on && it == m_scanSubscribed.end()) {
                m_rewindClient->subscribe(id, dmr::rewind::SessionType::GroupVoice);
                m_scanSubscribed.push_back(id);
            } else if (!on && it != m_scanSubscribed.end()) {
                m_rewindClient->unsubscribe(id, dmr::rewind::SessionType::GroupVoice);
                m_scanSubscribed.erase(it);
            }
            if (m_scanSubscribed.empty()) stopScanOn(m_lastHeardTalkgroup);
            else startScan(); // refreshes the label
        }
        updateScanButtonEnabled();
    });
    connect(m_favouritesList, &QListWidget::itemActivated, this, applyFavourite);

    // Remove via right-click menu or the Delete key.
    m_favouritesList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_favouritesList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QListWidgetItem *item = m_favouritesList->itemAt(pos);
        if (!item) return;
        QMenu menu;
        QAction *remove = menu.addAction("Remove from favourites");
        if (menu.exec(m_favouritesList->viewport()->mapToGlobal(pos)) == remove) removeFavouriteItem(item);
    });
    auto *deleteShortcut = new QShortcut(QKeySequence::Delete, m_favouritesList);
    deleteShortcut->setContext(Qt::WidgetShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, [this] {
        if (QListWidgetItem *item = m_favouritesList->currentItem()) removeFavouriteItem(item);
    });

    // Callsign column shows "CALLSIGN (id)" via m_dmrIdDirectory (fetched
    // below), or just the id if that lookup hasn't loaded yet or doesn't
    // have this particular one. Talkgroup column similarly resolves a name
    // via m_talkgroupModel -- see displayCallsign()/displayTalkgroup().
    m_lastHeardTable = new QTableWidget(0, 3);
    m_lastHeardTable->setHorizontalHeaderLabels({"Time", "Callsign", "Talkgroup"});
    m_lastHeardTable->verticalHeader()->setVisible(false);
    m_lastHeardTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_lastHeardTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_lastHeardTable->setFocusPolicy(Qt::NoFocus); // a passive log, not a tab stop
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_lastHeardTable->setStyleSheet(theme::contentBackground("QTableWidget"));
    // Double-click a call to reply on its talkgroup (leaving scan if on).
    connect(m_lastHeardTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        QTableWidgetItem *tg = m_lastHeardTable->item(row, 2);
        if (!tg) return;
        uint32_t id = tg->data(Qt::UserRole).toUInt();
        if (id == 0) return;
        if (m_scanning) {
            stopScanOn(id);
        } else {
            m_privateCallCheck->setChecked(false);
            m_talkgroupCombo->lineEdit()->setText(displayTalkgroup(id));
        }
    });

    auto *tgRow = new QHBoxLayout;
    tgRow->addWidget(new QLabel("Talkgroup:"));
    tgRow->addWidget(m_talkgroupCombo, 1);
    tgRow->addWidget(m_privateCallCheck);

    m_scanButton = new QPushButton("Scan");
    m_scanButton->setCheckable(true);
    m_scanButton->setEnabled(false);
    m_scanButton->setToolTip("Listen to all favourites ticked for scanning (BrandMeister). PTT is off while scanning;\n"
                             "turning Scan off puts the talkgroup of the last call heard in the talkgroup box.");
    connect(m_scanButton, &QPushButton::toggled, this, [this](bool on) {
        if (on) startScan();
        else stopScanOn(m_lastHeardTalkgroup);
    });

    auto *bottomRow = new QHBoxLayout;
    bottomRow->addWidget(m_connectButton);
    bottomRow->addWidget(m_scanButton);
    bottomRow->addWidget(m_statusLabel, 1);

    auto *layout = new QVBoxLayout;
    m_networkCombo = new QComboBox;
    connect(m_networkCombo, &QComboBox::currentIndexChanged, this, [this] {
        applyNetwork(m_networkCombo->currentData().toString());
        emit networkChanged(m_network);
    });
    auto *networkRow = new QHBoxLayout;
    networkRow->addWidget(new QLabel("Network:"));
    networkRow->addWidget(m_networkCombo, 1);

    layout->addLayout(networkRow);
    layout->addLayout(tgRow);
    auto *subscriptionRow = new QHBoxLayout;
    subscriptionRow->addStretch(1);
    subscriptionRow->addWidget(m_unsubscribeButton);
    subscriptionRow->addWidget(m_addFavouriteButton);
    layout->addLayout(subscriptionRow);
    layout->addLayout(bottomRow);
    layout->addWidget(m_activeTalkgroupLabel);
    layout->addWidget(new QLabel("Favourites:"));
    layout->addWidget(m_favouritesList, 1);

    // Mic/speaker volume, at the bottom so it's always in reach mid-QSO.
    // Forwarded up (volumesChanged) so MainWindow can keep the D-Star
    // tab's sliders and the saved settings in step.
    m_audioLevels = new AudioLevelsPanel;
    connect(m_audioLevels, &AudioLevelsPanel::changed, this, [this](int mic, int speaker) {
        setVolumes(mic, speaker);
        emit volumesChanged(mic, speaker);
    });
    connect(m_audioLevels, &AudioLevelsPanel::committed, this, &ProtocolTab::volumesCommitted);
    connect(m_audioLevels, &AudioLevelsPanel::autoLevelToggled, this, [this](bool on) {
        m_autoLevel.setEnabled(on);
        emit autoLevelChanged(on);
    });
    // Record what's heard; only enabled while connected (see setConnected).
    connect(m_audioLevels, &AudioLevelsPanel::recordToggled, this, [this](bool on) {
        if (!on) {
            stopRecording();
            return;
        }
        if (startRecording(QString("DMR %1").arg(m_connectedNetwork == "brandmeister" ? "BrandMeister" : "TGIF")).isEmpty()) m_audioLevels->setRecording(false);
    });
    layout->addWidget(m_audioLevels);
    makeLargePttButton(m_pttButton);
    layout->addWidget(m_pttButton);

    // Level meters: peak of what the mic device is delivering and what's
    // going to the speaker (both after gain), polled from the AlsaPcm
    // objects. Idle when disconnected -- nothing reads or writes them, so
    // the bars just fall to zero. The mic meter only shows while PTT is
    // down (the capture thread keeps reading between overs, but that audio
    // goes nowhere); the peak is still taken so a stale one doesn't flash
    // up the moment PTT is pressed.
    auto *levelTimer = new QTimer(this);
    connect(levelTimer, &QTimer::timeout, this, [this] {
        int mic = m_capture.takePeak();
        m_audioLevels->updateLevels(m_pttActive.load() ? mic : 0, m_playback.takePeak());
        updateVocoderStatus();
    });
    levelTimer->start(50);

    auto *leftPanel = new QWidget;
    leftPanel->setLayout(layout);

    // Same left-panel/Last-Heard split as DStarTab, for a consistent look
    // across the two protocol tabs.
    auto *splitter = new QSplitter;
    m_splitter = splitter;
    splitter->addWidget(leftPanel);
    splitter->addWidget(m_lastHeardTable);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(splitter);

    // Load last run's cached DMR ID directory synchronously -- fast (it's
    // a local file), so Last Heard can resolve callsigns immediately
    // instead of waiting on the ~330k-line network fetch below to finish.
    dmr::loadCachedDmrIdDirectory(m_dmrIdDirectory);

    // Picks the network and, through applyNetwork(), loads its favourites.
    rebuildNetworkCombo();

    // One-shot background fetch of the live DMR ID directory (see
    // dmriddirectory.h), replacing the cached copy above once it lands
    // and refreshing the on-disk cache for next startup -- skipped
    // entirely if the cache is still fresh (matches Pi-Star's own 24h
    // reload interval for this exact directory), so this multi-megabyte
    // fetch doesn't happen on every single launch.
    if (!dmr::isDmrIdDirectoryCacheFresh(cache::ONE_DAY_SECONDS)) {
        std::thread([this] {
            QHash<uint32_t, QString> directory;
            QString error;
            bool ok = dmr::fetchDmrIdDirectory(directory, error);
            QMetaObject::invokeMethod(
                this,
                [this, ok, directory = std::move(directory), error]() mutable {
                    if (ok) {
                        m_dmrIdDirectory = std::move(directory);
                    } else {
                        std::fprintf(stderr, "dmrtab: DMR ID directory fetch failed: %s\n", error.toUtf8().constData());
                    }
                },
                Qt::QueuedConnection);
        }).detach();
    }
}

QWidget *DmrTab::spaceExemptFocusWidget() const { return m_talkgroupCombo->lineEdit(); }

QString DmrTab::displayCallsign(uint32_t dmrId) const {
    auto it = m_dmrIdDirectory.constFind(dmrId);
    if (it == m_dmrIdDirectory.constEnd()) return QString::number(dmrId);
    return it.value() + " (" + QString::number(dmrId) + ")";
}

QString DmrTab::displayTalkgroup(uint32_t dstId) const {
    QString name = m_talkgroupModel->nameForId(dstId);
    if (name.isEmpty()) return QString::number(dstId);
    return QString::number(dstId) + " — " + name;
}

void DmrTab::setActiveSubscription(uint32_t id, bool privateCall) {
    // m_activeId keeps 4000 (BrandMeister's "disconnect" TG) so it can still
    // be added as a favourite, but the label shows it as "None" since it
    // means no subscription. displayTalkgroup() falls back to the plain
    // numeric ID when there's no directory entry, which is always the case
    // for a private-call target (a subscriber ID, not a talkgroup).
    m_activeId = id;
    m_activePrivate = id != 0 && privateCall;
    bool none = id == 0 || id == 4000;
    m_activeTalkgroupLabel->setText(
        "Current subscription: " + (none ? QString("None") : displayTalkgroup(id) + (privateCall ? " (private call)" : "")));
    updateAddFavouriteEnabled();
    updateUnsubscribeButtonEnabled();
}

void DmrTab::updateAddFavouriteEnabled() {
    m_addFavouriteButton->setEnabled(m_activeId != 0 && !isFavourite(m_activeId, m_activePrivate));
}

bool DmrTab::isFavourite(uint32_t id, bool privateCall) const {
    for (int i = 0; i < m_favouritesList->count(); i++) {
        const QListWidgetItem *item = m_favouritesList->item(i);
        if (item->data(kFavouriteIdRole).toUInt() == id && item->data(kFavouritePrivateRole).toBool() == privateCall)
            return true;
    }
    return false;
}

void DmrTab::addFavouriteItem(uint32_t id, bool privateCall, bool monitor) {
    if (id == 0 || isFavourite(id, privateCall)) return;
    QString text = displayTalkgroup(id);
    if (id == 4000 && text == "4000") text += " — Disconnect";
    auto *item = new QListWidgetItem(text + (privateCall ? " (private call)" : ""));
    item->setData(kFavouriteIdRole, id);
    item->setData(kFavouritePrivateRole, privateCall);
    // The box ticks it for Scan: BrandMeister group talkgroups only.
    if (m_network == "brandmeister" && !privateCall && id != 4000) {
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(monitor ? Qt::Checked : Qt::Unchecked);
        item->setToolTip("Tick to include this talkgroup when scanning");
    }
    m_favouritesList->addItem(item);
}

void DmrTab::removeFavouriteItem(QListWidgetItem *item) {
    delete m_favouritesList->takeItem(m_favouritesList->row(item));
    saveFavourites();
    updateAddFavouriteEnabled();
}

void DmrTab::selectFavourite(uint32_t id, bool privateCall) {
    m_privateCallCheck->setChecked(privateCall);
    m_talkgroupCombo->lineEdit()->setText(privateCall ? QString::number(id) : displayTalkgroup(id));
}

void DmrTab::loadFavourites() {
    QFile f(favouritesFilePath(m_network));
    if (!f.open(QIODevice::ReadOnly)) return;
    for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array()) {
        QJsonObject o = v.toObject();
        addFavouriteItem(static_cast<uint32_t>(o["id"].toDouble()), o["private"].toBool(), o["monitor"].toBool());
    }
}

void DmrTab::saveFavourites() const {
    QJsonArray array;
    for (int i = 0; i < m_favouritesList->count(); i++) {
        const QListWidgetItem *item = m_favouritesList->item(i);
        QJsonObject o;
        o["id"] = static_cast<double>(item->data(kFavouriteIdRole).toUInt());
        o["private"] = item->data(kFavouritePrivateRole).toBool();
        if (item->flags() & Qt::ItemIsUserCheckable) o["monitor"] = item->checkState() == Qt::Checked;
        array.append(o);
    }
    QFile f(favouritesFilePath(m_network));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(array).toJson(QJsonDocument::Indented));
}

void DmrTab::applySettings(const GuiSettings &settings) {
    m_settings = settings;
    rebuildNetworkCombo();
}

bool DmrTab::networkConfigured(const QString &network) const {
    if (m_settings.dmrId == 0) return false;
    if (network == "brandmeister") return !m_settings.bmServer.isEmpty() && !m_settings.bmPassword.isEmpty();
    if (network == "tgif") return !m_settings.tgifServer.isEmpty() && !m_settings.tgifPassword.isEmpty();
    return false;
}

void DmrTab::rebuildNetworkCombo() {
    // Keep whatever's selected if it's still configured; otherwise fall
    // back to the one the settings last used, then to any that's left.
    QString wanted = m_network.isEmpty() ? m_settings.dmrNetwork : m_network;
    {
        QSignalBlocker block(m_networkCombo);
        m_networkCombo->clear();
        if (networkConfigured("brandmeister")) m_networkCombo->addItem("BrandMeister", "brandmeister");
        if (networkConfigured("tgif")) m_networkCombo->addItem("TGIF", "tgif");
        int index = m_networkCombo->findData(wanted);
        if (index >= 0) m_networkCombo->setCurrentIndex(index);
    }
    applyNetwork(m_networkCombo->currentData().toString()); // empty when none are configured
}

void DmrTab::applyNetwork(const QString &network) {
    bool changed = network != m_network;
    m_network = network;
    if (changed && !network.isEmpty()) {
        m_talkgroupModel->setNetwork(network);
        m_talkgroupModel->refresh();
    }
    m_settings.dmrNetwork = network.isEmpty() ? m_settings.dmrNetwork : network;

    bool tgif = network == "tgif";
    // TGIF has no private calls (its FAQ lists them as not implemented).
    if (tgif) m_privateCallCheck->setChecked(false);
    m_privateCallCheck->setEnabled(!tgif);
    updateTalkgroupPlaceholder();

    if (changed) {
        // Each network has its own favourites, and a subscription on one
        // means nothing on the other.
        m_favouritesList->clear();
        loadFavourites();
        setActiveSubscription(0, false);
    }
    updateConnectEnabled();
    if (network.isEmpty() && !m_connected && !m_busy) {
        m_statusLabel->setText("Set up a DMR network (ID, server, password) in Settings.");
    } else if (changed && !m_connected && !m_busy) {
        m_statusLabel->setText("Disconnected.");
    }
}

void DmrTab::updateConnectEnabled() {
    m_connectButton->setEnabled(!m_busy && (m_connected || !m_network.isEmpty()));
}

void DmrTab::updateTalkgroupPlaceholder() {
    QString hint;
    if (m_network == "tgif")
        hint = "Talkgroup, e.g. 9990 (Parrot echo test) or a number/name to search...";
    else if (m_privateCall.load())
        hint = "Target DMR ID, e.g. 9990 (BrandMeister Parrot echo test)";
    else
        hint = "Talkgroup, e.g. 91 (World-wide) or a number/name to search...";
    m_talkgroupCombo->lineEdit()->setPlaceholderText(hint);
}

uint32_t DmrTab::currentTalkgroupId() const {
    QString text = m_talkgroupCombo->currentText();
    int i = 0;
    while (i < text.size() && !text.at(i).isDigit()) i++;
    int start = i;
    while (i < text.size() && text.at(i).isDigit()) i++;
    if (i == start) return 0;
    return text.mid(start, i - start).toUInt();
}

void DmrTab::resubscribeIfOpenTerminal() {
    if (!m_rewindClient || m_scanning) return;
    uint32_t id = currentTalkgroupId();
    if (id == 0) return;
    bool privateCall = m_privateCall.load();
    if (id == m_subscribedTalkgroup && privateCall == m_subscribedPrivate) return;

    if (m_subscribedTalkgroup != 0) {
        m_rewindClient->unsubscribe(m_subscribedTalkgroup, m_subscribedPrivate ? dmr::rewind::SessionType::PrivateVoice
                                                                                 : dmr::rewind::SessionType::GroupVoice);
    }
    m_rewindClient->subscribe(id, privateCall ? dmr::rewind::SessionType::PrivateVoice
                                               : dmr::rewind::SessionType::GroupVoice);
    m_subscribedTalkgroup = id;
    m_subscribedPrivate = privateCall;
    // Unlike Homebrew (where this label tracks the last-transmitted TG,
    // since that's the only thing that actually determines RX there),
    // Open DMR Terminal's subscription genuinely is the current RX
    // target -- update the label to match.
    setActiveSubscription(id, privateCall);
}

void DmrTab::onConnectClicked() {
    if (m_busy) return;
    if (m_connected) {
        startDisconnect();
    } else {
        startConnect();
    }
}

void DmrTab::startConnect() {
    if (m_network.isEmpty()) return; // Connect is disabled then; belt and braces
    bool openTerminal = m_network == "brandmeister";
    QString server = openTerminal ? m_settings.bmServer : m_settings.tgifServer;
    if (m_settings.dmrId == 0) {
        QMessageBox::information(this, "No DMR ID", "Set your DMR ID in Settings first.");
        return;
    }
    if (m_settings.thumbdvTarget().isEmpty()) {
        QMessageBox::warning(this, "No ThumbDV device", "Set your ThumbDV (serial device or AMBEServer host) in Settings first.");
        return;
    }

    m_connectButton->setStyleSheet("");
    m_statusLabel->setStyleSheet(theme::statusLabelStyle());
    m_connectedNetwork = m_network;
    setBusy(true, "Connecting to " + server + "...");

    if (m_worker.joinable()) m_worker.join();
    m_worker = std::thread(&DmrTab::connectWorker, this, m_settings, m_network);
}

void DmrTab::connectWorker(GuiSettings settings, QString network) {
    QString error;
    bool ok = true;
    // BrandMeister is reached via Open DMR Terminal, TGIF via Homebrew.
    bool openTerminal = network == "brandmeister";

    m_dv = std::make_unique<SerialDV::DVController>();
    if (!m_dv->open(settings.thumbdvTarget().toStdString())) {
        error = "Failed to open ThumbDV " + settings.thumbdvTarget();
        ok = false;
    } else {
        checkThumbdvLatency(settings);
        m_vocoder = std::make_unique<audio::VocoderPipeline>(*m_dv, SerialDV::DVRate3600x2450);
        if (!m_vocoder->ok()) {
            error = "ThumbDV " + settings.thumbdvTarget() + " didn't accept DMR's AMBE+2 rate";
            ok = false;
        }
    }

    if (ok && !m_capture.open(settings.audioInputDevice.toStdString(), SND_PCM_STREAM_CAPTURE)) {
        error = "Failed to open audio input device " + settings.audioInputDevice;
        if (!m_capture.openError().empty()) error += ": " + QString::fromStdString(m_capture.openError());
        ok = false;
    }

    if (ok && !m_playback.open(settings.audioOutputDevice.toStdString(), SND_PCM_STREAM_PLAYBACK)) {
        error = "Failed to open audio output device " + settings.audioOutputDevice;
        if (!m_playback.openError().empty()) error += ": " + QString::fromStdString(m_playback.openError());
        ok = false;
    }

    QString server = openTerminal ? settings.bmServer : settings.tgifServer;
    QString host = server;
    uint16_t port = openTerminal ? dmr::rewind::DEFAULT_PORT : dmr::HOMEBREW_MASTER_PORT;
    int colonIndex = host.lastIndexOf(':');
    if (colonIndex >= 0) {
        port = static_cast<uint16_t>(host.mid(colonIndex + 1).toUInt());
        host = host.left(colonIndex);
    }

    // headerSink/voiceRxSink are set identically either way, through the
    // shared DmrTransport interface -- only setup (open/identity/link)
    // differs enough between the two protocols to need its own branch.
    auto headerSink = [this](uint32_t srcId, uint32_t dstId) {
        // Runs on the network thread once client->run() starts -- marshal
        // to the GUI thread rather than touching widgets directly here.
        QMetaObject::invokeMethod(
            this, [this, srcId, dstId]() { onHeaderReceived(srcId, dstId); }, Qt::QueuedConnection);
    };

    dmr::LinkResult result = dmr::LinkResult::Timeout;

    if (ok && openTerminal) {
        auto client = std::make_unique<dmr::rewind::RewindClient>();
        if (!client->open(host.toStdString(), port)) {
            error = "Failed to open network socket to " + server;
            ok = false;
        } else {
            client->setIdentity(settings.dmrId, settings.bmPassword.toStdString(), "DV3000Client");
            client->setVoiceRxSink(dmr::makeVoiceRxHandler(m_vocoder.get(), &m_rxQueue));
            client->setHeaderSink(headerSink);
            result = client->link();
            if (result != dmr::LinkResult::Success) {
                error = QString("Master rejected the connection: %1").arg(dmr::ToString(result));
                ok = false;
            }
            // No subscribe() here, even if the talkgroup field is filled
            // in -- the first subscription happens at PTT-down (see
            // resubscribeIfOpenTerminal()).
            m_rewindClient = client.get();
            m_client = std::move(client);
        }
    } else if (ok) {
        auto client = std::make_unique<dmr::DmrClient>();
        if (!client->open(host.toStdString(), port)) {
            error = "Failed to open network socket to " + server;
            ok = false;
        } else {
            dmr::RepeaterConfig config;
            config.callsign = settings.callsign.toStdString();
            config.description = settings.dmrDescription.toStdString();
            config.url = settings.dmrUrl.toStdString();
            // Frequency, color code and time slot keep RepeaterConfig's
            // hardcoded defaults -- see its comment.
            config.latitude = static_cast<float>(settings.dmrLatitude);
            config.longitude = static_cast<float>(settings.dmrLongitude);
            config.location = settings.dmrLocation.toStdString();
            // 9-digit repeater ID (dmrId + 2-digit suffix) when a suffix is
            // set, so this instance can run alongside another client under
            // the same DMR ID -- see GuiSettings::dmrIdSuffix. Blank/invalid
            // = plain ID.
            uint32_t repeaterId = settings.dmrId;
            if (settings.dmrIdSuffix.size() == 2) repeaterId = settings.dmrId * 100 + settings.dmrIdSuffix.toUInt();
            std::fprintf(stderr, "dmrtab: repeater ID %u (DMR ID %u%s)\n", repeaterId, settings.dmrId,
                         repeaterId == settings.dmrId ? "" : " + suffix");
            client->setIdentity(settings.dmrId, settings.tgifPassword.toStdString(), config, repeaterId);
            client->setVoiceRxSink(dmr::makeVoiceRxHandler(m_vocoder.get(), &m_rxQueue));
            client->setHeaderSink(headerSink);
            result = client->link();
            if (result != dmr::LinkResult::Success) {
                error = QString("Master rejected the connection: %1").arg(dmr::ToString(result));
                ok = false;
            }
            m_client = std::move(client);
        }
    }

    if (!ok) {
        m_client.reset();
        m_rewindClient = nullptr;
        m_capture.close();
        m_playback.close();
        m_vocoder.reset();
        if (m_dv) m_dv->close();
        m_dv.reset();
    }

    QMetaObject::invokeMethod(
        this, [this, ok, error]() { onConnectFinished(ok, error); }, Qt::QueuedConnection);
}

void DmrTab::onConnectFinished(bool ok, QString error) {
    if (!ok) {
        setBusy(false, "Connect failed: " + error);
        m_connectButton->setStyleSheet(kErrorButtonStyle);
        m_statusLabel->setStyleSheet(theme::errorLabelStyle());
        QMessageBox::warning(this, "Connect failed", error);
        return;
    }

    m_pttActive.store(false);
    dmr::g_running = 1;
    m_captureThread = std::thread(
        dmr::captureThread, m_vocoder.get(), &m_capture, m_client.get(), [this] { return m_talkgroup.load(); },
        [this] { return m_privateCall.load() ? dmr::CallType::Private : dmr::CallType::Group; },
        [this] { return m_pttActive.load(); });
    m_playbackThread = std::thread(audio::playbackThread, &m_playback, &m_rxQueue, &dmr::g_running, &m_recorder,
                                   &m_autoLevel);
    m_networkThread = std::thread([this] { m_client->run(); });

    setConnected(true, "Connected to " + (m_connectedNetwork == "brandmeister" ? m_settings.bmServer : m_settings.tgifServer));
}

void DmrTab::startDisconnect() {
    setBusy(true, "Disconnecting...");
    m_unsubscribeButton->setEnabled(false); // see stopSessionBlocking()
    if (m_worker.joinable()) m_worker.join();
    m_worker = std::thread(&DmrTab::disconnectWorker, this);
}

void DmrTab::disconnectWorker() {
    stopSessionBlocking();
    QMetaObject::invokeMethod(this, [this]() { onDisconnectFinished(); }, Qt::QueuedConnection);
}

void DmrTab::onDisconnectFinished() {
    m_client.reset();
    m_rewindClient = nullptr;
    m_subscribedTalkgroup = 0;
    m_subscribedPrivate = false;
    m_dv.reset();
    setActiveSubscription(0, false);
    setConnected(false, "Disconnected.");
}

void DmrTab::onHeaderReceived(uint32_t srcId, uint32_t dstId) { addLastHeardEntry(srcId, dstId); }

void DmrTab::addLastHeardEntry(uint32_t srcId, uint32_t dstId) {
    m_lastHeardTable->insertRow(0);
    m_lastHeardTable->setItem(0, 0, new QTableWidgetItem(QTime::currentTime().toString("HH:mm:ss")));
    m_lastHeardTable->setItem(0, 1, new QTableWidgetItem(displayCallsign(srcId)));
    auto *tgItem = new QTableWidgetItem(displayTalkgroup(dstId));
    tgItem->setData(Qt::UserRole, dstId);
    m_lastHeardTable->setItem(0, 2, tgItem);
    // Only a call on a scanned talkgroup during the scan is somewhere Scan
    // off should go.
    if (m_scanning && std::find(m_scanSubscribed.begin(), m_scanSubscribed.end(), dstId) != m_scanSubscribed.end())
        m_lastHeardTalkgroup = dstId;

    constexpr int kMaxLastHeardRows = 100;
    while (m_lastHeardTable->rowCount() > kMaxLastHeardRows) {
        m_lastHeardTable->removeRow(m_lastHeardTable->rowCount() - 1);
    }
}

void DmrTab::stopSessionBlocking() {
    dmr::g_running = 0;
    m_pttActive.store(false);
    if (m_captureThread.joinable()) m_captureThread.join();
    if (m_playbackThread.joinable()) m_playbackThread.join();
    if (m_networkThread.joinable()) m_networkThread.join();
    // Open DMR Terminal only: drop the subscription explicitly rather
    // than relying on the server to clean it up after Close. Read here
    // without the GUI thread's involvement -- startDisconnect() disables
    // the Unsubscribe button first, and closeEvent() runs on the GUI
    // thread itself, so nothing else touches these meanwhile.
    if (m_rewindClient && m_subscribedTalkgroup != 0) {
        m_rewindClient->unsubscribe(m_subscribedTalkgroup, m_subscribedPrivate ? dmr::rewind::SessionType::PrivateVoice
                                                                                 : dmr::rewind::SessionType::GroupVoice);
    }
    if (m_rewindClient)
        for (uint32_t id : m_scanSubscribed) m_rewindClient->unsubscribe(id, dmr::rewind::SessionType::GroupVoice);
    if (m_client) m_client->disconnect();
    m_capture.close();
    m_playback.close();
    // Waits for anything still in flight; after the threads above, since
    // they submit to it.
    m_vocoder.reset();
    if (m_dv) m_dv->close();
    dmr::g_running = 1;
}

// Applied to the AlsaPcm objects themselves, which outlive any one
// connection -- so this works while disconnected too and carries over to
// the next connect.
void DmrTab::setAutoLevel(bool on) {
    m_audioLevels->setAutoLevel(on);
    m_autoLevel.setEnabled(on);
}

void DmrTab::setVolumes(int mic, int speaker) {
    m_audioLevels->setVolumes(mic, speaker);
    m_capture.setGain(sliderToGain(mic));
    m_playback.setGain(sliderToGain(speaker));
}

void DmrTab::setBusy(bool busy, const QString &status) {
    m_busy = busy;
    // Talkgroup only matters once PTT is pressed (chosen dynamically per
    // transmission, not at connect time -- see the class comment), so it
    // stays editable even mid-connection, and Connect never depends on it.
    m_statusLabel->setText(status);
    m_networkCombo->setEnabled(!busy && !m_connected);
    updateConnectEnabled();
    updateScanButtonEnabled();
    emit stateChanged();
}

void DmrTab::setConnected(bool connected, const QString &status) {
    m_connected = connected;
    m_connectedStatus = connected ? status : QString();
    m_vocoderDown = false;
    if (connected) resetThumbdvTiming();
    else clearVocoderShared();
    m_audioLevels->setRecordEnabled(connected);
    if (!connected) {
        // The playback thread has stopped by now, so the file is complete.
        stopRecording();
        m_audioLevels->setRecording(false);
    }
    m_connectButton->setText(connected ? "Disconnect" : "Connect");
    m_connectButton->setStyleSheet(connected ? kConnectedButtonStyle : "");
    m_statusLabel->setStyleSheet(theme::statusLabelStyle());
    if (!connected) {
        m_pttButton->setChecked(false); // in case we disconnected mid-send
        m_scanning = false;
        m_scanSubscribed.clear();
        QSignalBlocker block(m_scanButton);
        m_scanButton->setChecked(false);
    }
    updatePttButtonEnabled();
    updateUnsubscribeButtonEnabled();
    setBusy(false, status);
    updateScanButtonEnabled();
}

void DmrTab::updateVocoderStatus() {
    // m_dv is only created and destroyed around connect/disconnect, and
    // m_connected is true (with m_busy false) only in between, both set
    // on this thread -- so while that holds it's safe to read here.
    if (!m_connected || m_busy || !m_dv) return;
    checkThumbdvTiming(*m_dv, m_settings.thumbdvIsNetwork());
    checkVocoderShared(m_vocoder.get(), m_settings.thumbdvIsNetwork());
    bool down = !m_dv->isResponding();
    if (down == m_vocoderDown) return;
    m_vocoderDown = down;
    m_statusLabel->setText(down ? m_connectedStatus + " — ThumbDV not responding" : m_connectedStatus);
    m_statusLabel->setStyleSheet(down ? theme::errorLabelStyle() : theme::statusLabelStyle());
}

void DmrTab::updatePttButtonEnabled() {
    m_pttButton->setEnabled(m_connected && !m_scanning && currentTalkgroupId() != 0);
    m_pttButton->setToolTip(m_scanning ? "Scanning: turn Scan off to talk" : QString());
}

std::vector<uint32_t> DmrTab::monitoredTalkgroups() const {
    std::vector<uint32_t> ids;
    for (int i = 0; i < m_favouritesList->count(); i++) {
        const QListWidgetItem *item = m_favouritesList->item(i);
        if ((item->flags() & Qt::ItemIsUserCheckable) && item->checkState() == Qt::Checked)
            ids.push_back(item->data(kFavouriteIdRole).toUInt());
    }
    return ids;
}

void DmrTab::updateScanButtonEnabled() {
    if (!m_scanButton) return;
    m_scanButton->setEnabled(m_connected && !m_busy && m_rewindClient &&
                             (m_scanning || !monitoredTalkgroups().empty()));
    // Lit like PTT while sending: PTT is off until Scan is.
    m_scanButton->setText(m_scanning ? "Scanning" : "Scan");
    m_scanButton->setStyleSheet(m_scanning ? kSendingButtonStyle : "");
}

void DmrTab::startScan() {
    if (!m_rewindClient) return;
    if (!m_scanning) {
        // Scanning replaces the single subscription, put back if the scan
        // ends with nothing heard.
        m_preScanTalkgroup = m_subscribedTalkgroup;
        m_preScanPrivate = m_subscribedPrivate;
        m_lastHeardTalkgroup = 0;
        if (m_subscribedTalkgroup != 0) {
            m_rewindClient->unsubscribe(m_subscribedTalkgroup, m_subscribedPrivate ? dmr::rewind::SessionType::PrivateVoice
                                                                                     : dmr::rewind::SessionType::GroupVoice);
            m_subscribedTalkgroup = 0;
            m_subscribedPrivate = false;
        }
        for (uint32_t id : monitoredTalkgroups()) {
            m_rewindClient->subscribe(id, dmr::rewind::SessionType::GroupVoice);
            m_scanSubscribed.push_back(id);
        }
        m_scanning = true;
        m_pttButton->setChecked(false);
        std::fprintf(stderr, "dmrtab: scanning %zu talkgroups\n", m_scanSubscribed.size());
    }
    QStringList names;
    for (uint32_t id : m_scanSubscribed) names << QString::number(id);
    m_activeTalkgroupLabel->setText("Scanning: TG " + names.join(", "));
    updatePttButtonEnabled();
    updateUnsubscribeButtonEnabled();
    updateScanButtonEnabled();
}

void DmrTab::stopScanOn(uint32_t talkgroup) {
    if (m_rewindClient)
        for (uint32_t id : m_scanSubscribed) m_rewindClient->unsubscribe(id, dmr::rewind::SessionType::GroupVoice);
    m_scanSubscribed.clear();
    bool wasScanning = m_scanning;
    m_scanning = false;
    {
        QSignalBlocker block(m_scanButton);
        m_scanButton->setChecked(false);
    }
    if (talkgroup != 0) {
        m_privateCallCheck->setChecked(false);
        m_talkgroupCombo->lineEdit()->setText(displayTalkgroup(talkgroup));
    }
    if (wasScanning) {
        if (talkgroup != 0) {
            // Back to the single subscription: the talkgroup box's.
            if (m_connected) resubscribeIfOpenTerminal();
        } else if (m_rewindClient && m_preScanTalkgroup != 0) {
            // Nothing heard: what was subscribed before the scan, whatever
            // the box says now.
            m_rewindClient->subscribe(m_preScanTalkgroup, m_preScanPrivate ? dmr::rewind::SessionType::PrivateVoice
                                                                           : dmr::rewind::SessionType::GroupVoice);
            m_subscribedTalkgroup = m_preScanTalkgroup;
            m_subscribedPrivate = m_preScanPrivate;
            setActiveSubscription(m_preScanTalkgroup, m_preScanPrivate);
        }
        if (m_subscribedTalkgroup == 0) setActiveSubscription(0, false);
        std::fprintf(stderr, "dmrtab: scan stopped, subscribed to %u\n", m_subscribedTalkgroup);
        updateUnsubscribeButtonEnabled();
    }
    updatePttButtonEnabled();
    updateScanButtonEnabled();
}

void DmrTab::updateUnsubscribeButtonEnabled() {
    m_unsubscribeButton->setEnabled(m_rewindClient && m_subscribedTalkgroup != 0);
}

void DmrTab::unsubscribeCurrent() {
    if (!m_rewindClient || m_subscribedTalkgroup == 0) return;
    m_rewindClient->unsubscribe(m_subscribedTalkgroup, m_subscribedPrivate ? dmr::rewind::SessionType::PrivateVoice
                                                                             : dmr::rewind::SessionType::GroupVoice);
    m_subscribedTalkgroup = 0;
    m_subscribedPrivate = false;
    setActiveSubscription(0, false);
}
