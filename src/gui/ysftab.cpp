#include "ysftab.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <cstring>

#include "audio_gain.h"
#include "audiolevelspanel.h"
#include "theme.h"
#include "ysf_audio.h"
#include "ysfreflectormodel.h"

namespace {
const char *kSendingButtonStyle = "background-color: #ff9800; color: white;";

constexpr int kFavouriteNameRole = Qt::UserRole;

QString dgIdText(int dgId) { return QString("%1").arg(dgId, 2, 10, QChar('0')); }

QString dgIdsFilePath() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(dir);
    return dir + "/ysf_dgids.json";
}

QString favouritesFilePath() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(dir);
    return dir + "/ysf_favourites.json";
}

// How Last Heard shows a stream's data type; only DN mode is played.
QString modeText(int dataType) {
    switch (dataType) {
    case 2: return "DN";
    case 3: return "VW (not played)";
    case 0: return "V/D 1 (not played)";
    case 1: return "data";
    default: return "?";
    }
}
} // namespace

YsfTab::YsfTab(const GuiSettings &settings, QWidget *parent) : ProtocolTab(parent), m_settings(settings) {
    m_model = new YsfReflectorModel(this);
    connect(m_model, &YsfReflectorModel::refreshFailed, this,
            [this](const QString &error) { setListStatus("Reflector list: " + error); });

    // Editable combo box with a completer, as on the D-Star page: typing
    // narrows a popup of matches.
    m_reflectorCombo = new QComboBox;
    m_reflectorCombo->setEditable(true);
    m_reflectorCombo->setInsertPolicy(QComboBox::NoInsert);
    m_reflectorCombo->setModel(m_model);
    m_reflectorCombo->setCurrentIndex(-1);
    m_reflectorCombo->lineEdit()->setPlaceholderText("Search (e.g. America, 03073)...");
    m_reflectorCombo->setToolTip("Search YSF reflectors by name, number or description (e.g. America, 03073, Parrot)");
    m_reflectorCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_reflectorCombo->setMinimumContentsLength(8);
    m_reflectorCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_reflectorCombo->setStyleSheet(theme::contentBackground("QComboBox QAbstractItemView"));

    // A list refresh resets the combo box: keep what was picked.
    connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this, [this] { m_pickBeforeReset = selectedName(); });
    connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
        m_reflectorCombo->setCurrentIndex(-1);
        for (int row = 0; !m_pickBeforeReset.isEmpty() && row < m_model->rowCount(); row++) {
            if (m_model->data(m_model->index(row, 0), YsfReflectorModel::NameRole).toString() == m_pickBeforeReset) {
                m_reflectorCombo->setCurrentIndex(row);
                break;
            }
        }
        m_pickBeforeReset.clear();
        updateConnectButtonEnabled();
    });

    auto *completer = new QCompleter(m_model, this);
    completer->setCompletionRole(Qt::DisplayRole);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->popup()->setStyleSheet(theme::contentBackground("QAbstractItemView"));
    // Wider than the sidebar's field, so names and descriptions fit.
    completer->popup()->setMinimumWidth(420);
    m_reflectorCombo->setCompleter(completer);
    connect(m_reflectorCombo->lineEdit(), &QLineEdit::textChanged, this, &YsfTab::updateConnectButtonEnabled);
    connect(m_reflectorCombo, &QComboBox::currentIndexChanged, this, &YsfTab::updateConnectButtonEnabled);

    // The DG-ID to transmit with. On reflectors with rooms (YCS, PA7LIM's
    // JAPANLINK) it picks the room when you key up -- including 00, which
    // JAPANLINK takes as its welcome room; connecting doesn't change room
    // (JAPANLINK puts you back in your last one). So it isn't stored with
    // favourites. Changeable while connected.
    m_dgIdBox = new QComboBox;
    for (int i = 0; i <= 99; i++) m_dgIdBox->addItem(dgIdText(i));
    m_dgIdBox->setToolTip("DG-ID for your transmissions (00-99). On reflectors with rooms, such as YCS servers\n"
                          "and JAPANLINK, it picks the room: your next transmission moves you to it.");
    {
        QFile f(dgIdsFilePath());
        if (f.open(QIODevice::ReadOnly)) m_dgIds = QJsonDocument::fromJson(f.readAll()).object();
    }
    connect(m_dgIdBox, &QComboBox::currentIndexChanged, this, [this](int dgId) {
        if (m_client) m_client->setDgId(dgId);
        if (m_dgIdReflector.isEmpty() || m_dgIds.value(m_dgIdReflector).toInt(-1) == dgId) return;
        m_dgIds[m_dgIdReflector] = dgId;
        QFile f(dgIdsFilePath());
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(m_dgIds).toJson(QJsonDocument::Indented));
    });

    m_connectButton = new ConnectButton;
    connect(m_connectButton, &QPushButton::clicked, this, [this] {
        if (m_busy) return;
        if (m_connected) startDisconnect();
        else startConnect();
    });

    m_pttButton = new QPushButton("PTT to send");
    m_pttButton->setEnabled(false);
    m_pttButton->setCheckable(true);
    connect(m_pttButton, &QPushButton::toggled, this, [this](bool sending) {
        m_pttActive.store(sending);
        m_pttButton->setText(sending ? "Sending (click to stop)" : "PTT to send");
        m_pttButton->setStyleSheet(sending ? kSendingButtonStyle : "");
        m_display->setTransmitting(sending);
    });

    // ---- The display: the reflector, then the latest stream (kept after
    // it ends, like a radio's display), and the status tile.
    m_display = new DisplayPanel("YSF");
    m_linkLabel = m_display->value(1.6, true);
    m_sourceLabel = m_display->value(3.4, true);
    m_timeLabel = m_display->secondary(1.15);
    m_destinationLabel = m_display->value();
    m_gatewayLabel = m_display->value();
    m_modeLabel = m_display->value();
    m_dgIdLabel = m_display->value();

    auto *linkRow = new QHBoxLayout;
    linkRow->setSpacing(12);
    linkRow->addWidget(m_display->fieldLabel("Reflector:"));
    linkRow->addWidget(m_linkLabel, 1);
    // A grid, for its baseline alignment: label and callsign differ in size.
    auto *fromRow = new QGridLayout;
    fromRow->setHorizontalSpacing(12);
    fromRow->addWidget(m_display->fieldLabel("From:"), 0, 0, Qt::AlignBaseline);
    fromRow->addWidget(m_sourceLabel, 0, 1, Qt::AlignBaseline);
    fromRow->setColumnStretch(1, 1);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(8);
    grid->addWidget(m_display->fieldLabel("To:"), 0, 0);
    grid->addWidget(m_destinationLabel, 0, 1);
    grid->addWidget(m_display->fieldLabel("Mode:"), 0, 2);
    grid->addWidget(m_modeLabel, 0, 3);
    grid->addWidget(m_display->fieldLabel("Via:"), 1, 0);
    grid->addWidget(m_gatewayLabel, 1, 1);
    grid->addWidget(m_display->fieldLabel("DG-ID:"), 1, 2);
    grid->addWidget(m_dgIdLabel, 1, 3);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(3, 1);

    QVBoxLayout *fields = m_display->fieldsLayout();
    fields->addSpacing(4);
    fields->addLayout(linkRow);
    fields->addSpacing(4);
    fields->addWidget(m_display->line());
    fields->addSpacing(6);
    fields->addLayout(fromRow);
    fields->addWidget(m_timeLabel);
    fields->addSpacing(8);
    fields->addLayout(grid);

    m_lastHeardTable = new QTableWidget(0, 5);
    m_lastHeardTable->setHorizontalHeaderLabels({"Time", "Callsign", "Via", "DG-ID", "Mode"});
    m_lastHeardTable->verticalHeader()->setVisible(false);
    m_lastHeardTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_lastHeardTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_lastHeardTable->setFocusPolicy(Qt::NoFocus);
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_lastHeardTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    m_lastHeardTable->setStyleSheet(theme::contentBackground("QTableWidget"));

    // ---- Favourites: reflector names. The star adds or removes the
    // picked reflector.
    m_favouriteStar = new FavouriteStar;
    m_favouriteStar->setEnabled(false);
    connect(m_favouriteStar, &QToolButton::clicked, this, [this] {
        QString name = selectedName();
        if (name.isEmpty()) return;
        for (int i = 0; i < m_favouritesList->count(); i++) {
            QListWidgetItem *item = m_favouritesList->item(i);
            if (item->data(kFavouriteNameRole).toString() == name) {
                removeFavouriteItem(item);
                return;
            }
        }
        addFavouriteItem(name);
        saveFavourites();
        updateFavouriteStar();
    });

    m_favouritesList = new QListWidget;
    m_favouritesList->setStyleSheet(theme::contentBackground("QListWidget"));
    auto applyFavourite = [this](QListWidgetItem *item) { selectFavourite(item->data(kFavouriteNameRole).toString()); };
    connect(m_favouritesList, &QListWidget::itemClicked, this, applyFavourite);
    connect(m_favouritesList, &QListWidget::itemActivated, this, applyFavourite);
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

    auto *emptyHint = new QLabel("Pick a reflector, then click \u2606 to add it here.");
    emptyHint->setWordWrap(true);
    emptyHint->setAlignment(Qt::AlignCenter);
    emptyHint->setEnabled(false); // the style's dimmed text
    emptyHint->setMargin(12);
    m_favouritesStack = new QStackedWidget;
    m_favouritesStack->addWidget(m_favouritesList);
    m_favouritesStack->addWidget(emptyHint);
    auto showHintWhenEmpty = [this] { m_favouritesStack->setCurrentIndex(m_favouritesList->count() ? 0 : 1); };
    connect(m_favouritesList->model(), &QAbstractItemModel::rowsInserted, this, showHintWhenEmpty);
    connect(m_favouritesList->model(), &QAbstractItemModel::rowsRemoved, this, showHintWhenEmpty);
    m_favouritesStack->setCurrentIndex(1);

    m_listStatus = new QLabel;
    m_listStatus->setWordWrap(true);
    m_listStatus->setEnabled(false);
    m_listStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_listStatus->hide();

    // ---- Left: the controls.
    auto *pickers = new QGridLayout;
    pickers->setHorizontalSpacing(8);
    pickers->setVerticalSpacing(10);
    pickers->addWidget(new QLabel("Reflector:"), 0, 0, Qt::AlignRight);
    pickers->addWidget(m_reflectorCombo, 0, 1);
    auto *dgIdRow = new QHBoxLayout;
    dgIdRow->setSpacing(6);
    dgIdRow->addWidget(m_dgIdBox);
    dgIdRow->addStretch();
    dgIdRow->addWidget(m_favouriteStar);
    pickers->addWidget(new QLabel("DG-ID:"), 1, 0, Qt::AlignRight);
    pickers->addLayout(dgIdRow, 1, 1);
    pickers->setColumnStretch(1, 1);

    m_modeSwitchSlot = new QVBoxLayout;
    m_modeSwitchSlot->setContentsMargins(0, 0, 0, 0);

    auto *controls = new QVBoxLayout;
    controls->setContentsMargins(14, 14, 14, 14);
    controls->setSpacing(14);
    controls->addLayout(m_modeSwitchSlot);
    controls->addLayout(pickers);
    controls->addWidget(m_connectButton);

    auto *divider = new QFrame;
    divider->setFrameShape(QFrame::HLine);
    divider->setFrameShadow(QFrame::Sunken);

    auto *favouritesHeading = new QLabel("Favourites");
    QFont headingFont = favouritesHeading->font();
    headingFont.setBold(true);
    favouritesHeading->setFont(headingFont);

    auto *sidebarLayout = new QVBoxLayout;
    sidebarLayout->setContentsMargins(0, 0, 0, 0);
    sidebarLayout->setSpacing(0);
    sidebarLayout->addLayout(controls);
    sidebarLayout->addWidget(divider);
    auto *favouritesLayout = new QVBoxLayout;
    favouritesLayout->setContentsMargins(14, 10, 14, 10);
    favouritesLayout->setSpacing(6);
    favouritesLayout->addWidget(favouritesHeading);
    favouritesLayout->addWidget(m_favouritesStack, 1);
    favouritesLayout->addWidget(m_listStatus);
    sidebarLayout->addLayout(favouritesLayout, 1);

    auto *sidebar = new QWidget;
    sidebar->setLayout(sidebarLayout);
    sidebar->setMinimumWidth(250);
    sidebar->setMaximumWidth(360);

    // ---- Right: display and Last Heard, then PTT and levels.
    auto *lastHeardHeading = new QLabel("Last Heard");
    lastHeardHeading->setFont(headingFont);
    auto *lastHeardBox = new QWidget;
    auto *lastHeardLayout = new QVBoxLayout(lastHeardBox);
    lastHeardLayout->setContentsMargins(0, 0, 0, 0);
    lastHeardLayout->setSpacing(8);
    lastHeardLayout->addWidget(lastHeardHeading);
    lastHeardLayout->addWidget(m_lastHeardTable, 1);
    lastHeardBox->setMinimumWidth(260);

    auto *displaySplitter = new QSplitter;
    displaySplitter->setChildrenCollapsible(false);
    displaySplitter->setHandleWidth(14);
    displaySplitter->addWidget(m_display);
    displaySplitter->addWidget(lastHeardBox);
    displaySplitter->setStretchFactor(0, 3);
    displaySplitter->setStretchFactor(1, 2);

    m_audioLevels = new AudioLevelsPanel(AudioLevelsPanel::Style::Strip);
    connect(m_audioLevels, &AudioLevelsPanel::changed, this, [this](int mic, int speaker) {
        setVolumes(mic, speaker);
        emit volumesChanged(mic, speaker);
    });
    connect(m_audioLevels, &AudioLevelsPanel::committed, this, &ProtocolTab::volumesCommitted);
    connect(m_audioLevels, &AudioLevelsPanel::autoLevelToggled, this, [this](bool on) {
        m_autoLevel.setEnabled(on);
        emit autoLevelChanged(on);
    });
    connect(m_audioLevels, &AudioLevelsPanel::recordToggled, this, [this](bool on) {
        if (!on) {
            stopRecording();
            return;
        }
        if (startRecording("YSF " + m_connectedName).isEmpty()) m_audioLevels->setRecording(false);
    });
    makeLargePttButton(m_pttButton);

    auto *right = new QWidget;
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(16, 16, 16, 16);
    rightLayout->setSpacing(14);
    rightLayout->addWidget(displaySplitter, 1);
    rightLayout->addWidget(m_pttButton);
    rightLayout->addWidget(m_audioLevels);

    auto *levelTimer = new QTimer(this);
    connect(levelTimer, &QTimer::timeout, this, [this] {
        int mic = m_capture.takePeak();
        m_audioLevels->updateLevels(m_pttActive.load() ? mic : 0, m_playback.takePeak());
        updateVocoderStatus();
        updateReceiving();
    });
    levelTimer->start(50);

    // Sidebar | radio.
    auto *splitter = new QSplitter;
    m_splitter = splitter; // the sidebar width follows from page to page
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(sidebar);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({270, 900});

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(splitter);

    loadFavourites();
    m_model->refresh();
    updateConnectButtonEnabled();
}

QWidget *YsfTab::spaceExemptFocusWidget() const { return m_reflectorCombo->lineEdit(); }

int YsfTab::selectedRow() const {
    int row = m_reflectorCombo->currentIndex();
    QString text = m_reflectorCombo->currentText();
    if (row >= 0 && text == m_model->data(m_model->index(row, 0), Qt::DisplayRole).toString()) return row;
    QString typed = text.trimmed();
    if (typed.isEmpty()) return -1;
    for (int r = 0; r < m_model->rowCount(); r++) {
        QModelIndex index = m_model->index(r, 0);
        QString display = m_model->data(index, Qt::DisplayRole).toString();
        if (m_model->data(index, YsfReflectorModel::NameRole).toString().compare(typed, Qt::CaseInsensitive) == 0 ||
            display.endsWith("(" + typed + ")"))
            return r;
    }
    return -1;
}

QString YsfTab::selectedName() const {
    int row = selectedRow();
    return row >= 0 ? m_model->data(m_model->index(row, 0), YsfReflectorModel::NameRole).toString() : QString();
}

void YsfTab::rememberedDgIdFor(const QString &reflector) {
    if (!m_dgIdBox || reflector == m_dgIdReflector) return;
    m_dgIdReflector = reflector;
    if (!reflector.isEmpty()) m_dgIdBox->setCurrentIndex(m_dgIds.value(reflector).toInt(0));
}

void YsfTab::updateConnectButtonEnabled() {
    // The box follows the picked reflector -- not while connected, when it
    // belongs to the connected one whatever the picker shows.
    int row = selectedRow();
    if (!m_connected && !m_busy) rememberedDgIdFor(selectedName());
    if (!m_connectButton) return; // a signal during construction
    m_connectButton->setEnabled(!m_busy && (m_connected || row >= 0));
    updateFavouriteStar();
    if (m_linkLabel && !m_connected) updateLinkText();
}

void YsfTab::startConnect() {
    int row = selectedRow();
    if (row < 0) {
        QMessageBox::information(this, "No reflector selected", "Pick a YSF reflector from the list first.");
        return;
    }
    if (m_settings.thumbdvTarget().isEmpty()) {
        QMessageBox::warning(this, "No ThumbDV device", "Set your ThumbDV (serial device or AMBEServer host) in Settings first.");
        return;
    }
    QModelIndex index = m_model->index(row, 0);
    QString name = m_model->data(index, YsfReflectorModel::NameRole).toString();
    QString host = m_model->data(index, YsfReflectorModel::HostRole).toString();
    int port = m_model->data(index, YsfReflectorModel::PortRole).toInt();
    setBusy(true, "Connecting to " + name + "...");
    if (m_worker.joinable()) m_worker.join();
    m_worker = std::thread(&YsfTab::connectWorker, this, name, host, port, m_settings);
}

void YsfTab::connectWorker(QString name, QString host, int port, GuiSettings settings) {
    QString error;
    bool ok = true;

    m_dv = std::make_unique<SerialDV::DVController>();
    if (!m_dv->open(settings.thumbdvTarget().toStdString())) {
        error = "Failed to open ThumbDV " + settings.thumbdvTarget();
        ok = false;
    } else {
        checkThumbdvLatency(settings);
        // YSF DN mode's AMBE+2 is at DMR's rate.
        m_vocoder = std::make_unique<audio::VocoderPipeline>(*m_dv, SerialDV::DVRate3600x2450);
        if (!m_vocoder->ok()) {
            error = "ThumbDV " + settings.thumbdvTarget() + " didn't accept YSF's AMBE rate";
            ok = false;
        } else {
            // A frame of silence, to fill out the last YSF frame of each
            // transmission.
            static const short silentPcm[SerialDV::MBE_AUDIO_BLOCK_SIZE] = {};
            m_vocoder->encode(silentPcm, [this](const uint8_t *ambe) { std::memcpy(m_silence, ambe, sizeof(m_silence)); });
            m_vocoder->drain();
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
    if (ok) {
        m_client = std::make_unique<ysf::YsfClient>();
        m_client->setDgId(m_dgIdBox->currentIndex());
        // On the network thread once run() starts: decoded through the
        // vocoder; stream starts marshalled to the GUI thread.
        m_client->setVoiceSink([this](const uint8_t *ambe) {
            m_rx.frame();
            m_vocoder->decode(ambe, [this](const short *pcm) { m_rxQueue.push(pcm); });
        });
        m_client->setStreamStartSink([this](const ysf::StreamInfo &info) {
            QMetaObject::invokeMethod(this, [this, info] { onStreamStarted(info); }, Qt::QueuedConnection);
        });
        ysf::g_running = 1;
        if (!m_client->open(host.toStdString(), port)) {
            error = "Failed to open network socket to " + host;
            ok = false;
        } else if (!m_client->link(settings.callsign.toStdString())) {
            error = "No answer from " + name + " (" + host + ":" + QString::number(port) + ")";
            ok = false;
        }
    }
    if (!ok) {
        m_client.reset();
        m_capture.close();
        m_playback.close();
        m_vocoder.reset();
        if (m_dv) m_dv->close();
        m_dv.reset();
    }
    QMetaObject::invokeMethod(
        this, [this, ok, error, name] { onConnectFinished(ok, error, name); }, Qt::QueuedConnection);
}

void YsfTab::onConnectFinished(bool ok, QString error, QString name) {
    if (!ok) {
        setBusy(false, "Connect failed: " + error, DisplayPanel::Status::Error);
        QMessageBox::warning(this, "Connect failed", error);
        return;
    }
    clearStreamFields();
    m_connectedName = name;
    m_pttActive.store(false);
    m_captureThread = std::thread(ysf::captureThread, m_vocoder.get(), &m_capture, m_client.get(), m_silence,
                                  [this] { return m_pttActive.load(); });
    m_playbackThread =
        std::thread(audio::playbackThread, &m_playback, &m_rxQueue, &ysf::g_running, &m_recorder, &m_autoLevel, 0);
    // run() returning by itself means the reflector went silent.
    m_networkThread = std::thread([this] {
        m_client->run(&ysf::g_running);
        if (!ysf::g_running) return;
        QMetaObject::invokeMethod(
            this,
            [this] {
                if (!m_connected || m_busy) return;
                m_lostConnection = true;
                startDisconnect();
            },
            Qt::QueuedConnection);
    });
    setConnected(true, "Connected to " + name, DisplayPanel::Status::Connected);
}

void YsfTab::onStreamStarted(ysf::StreamInfo info) {
    QString source = QString::fromStdString(info.source);
    m_sourceLabel->setText(source);
    m_destinationLabel->setText(QString::fromStdString(info.destination));
    m_gatewayLabel->setText(QString::fromStdString(info.gateway));
    m_modeLabel->setText(modeText(info.dataType));
    m_dgIdLabel->setText(info.dgId < 0 ? "?" : dgIdText(info.dgId));
    for (QLabel *label : {m_sourceLabel, m_destinationLabel, m_gatewayLabel})
        if (label->text().trimmed().isEmpty()) label->setText("—");
    m_timeLabel->setText(QTime::currentTime().toString("HH:mm:ss") + "  •  YSF");
    // Lit until the audio stops -- at once for a stream that isn't played
    // (VW, data): no frames come, so 3 s after the header.
    m_rx.header();
    m_display->setReceiving(true);
    m_sourceLabel->setStyleSheet(QString("color: %1;").arg(m_display->talkingColor()));

    m_lastHeardTable->insertRow(0);
    m_lastHeardTable->setItem(0, 0, new QTableWidgetItem(QTime::currentTime().toString("HH:mm:ss")));
    m_lastHeardTable->setItem(0, 1, new QTableWidgetItem(source));
    m_lastHeardTable->setItem(0, 2, new QTableWidgetItem(QString::fromStdString(info.gateway)));
    m_lastHeardTable->setItem(0, 3, new QTableWidgetItem(info.dgId < 0 ? "?" : dgIdText(info.dgId)));
    m_lastHeardTable->setItem(0, 4, new QTableWidgetItem(modeText(info.dataType)));
    while (m_lastHeardTable->rowCount() > 100) m_lastHeardTable->removeRow(m_lastHeardTable->rowCount() - 1);
}

void YsfTab::startDisconnect() {
    setBusy(true, "Disconnecting...");
    if (m_worker.joinable()) m_worker.join();
    m_worker = std::thread([this] {
        stopSessionBlocking();
        QMetaObject::invokeMethod(this, [this] { onDisconnectFinished(); }, Qt::QueuedConnection);
    });
}

void YsfTab::onDisconnectFinished() {
    m_client.reset();
    m_dv.reset();
    if (m_lostConnection) {
        m_lostConnection = false;
        setConnected(false, "Connection to " + m_connectedName + " lost.", DisplayPanel::Status::Error);
        return;
    }
    setConnected(false, "Disconnected.");
}

void YsfTab::stopSessionBlocking() {
    ysf::g_running = 0;
    m_pttActive.store(false);
    if (m_captureThread.joinable()) m_captureThread.join();
    if (m_playbackThread.joinable()) m_playbackThread.join();
    if (m_networkThread.joinable()) m_networkThread.join();
    if (m_client) m_client->disconnect();
    m_capture.close();
    m_playback.close();
    m_vocoder.reset(); // after the threads that submit to it
    if (m_dv) m_dv->close();
    ysf::g_running = 1;
}

void YsfTab::setAutoLevel(bool on) {
    m_audioLevels->setAutoLevel(on);
    m_autoLevel.setEnabled(on);
}

void YsfTab::setVolumes(int mic, int speaker) {
    m_audioLevels->setVolumes(mic, speaker);
    m_capture.setGain(sliderToGain(mic));
    m_playback.setGain(sliderToGain(speaker));
}

void YsfTab::setBusy(bool busy, const QString &status, DisplayPanel::Status kind) {
    m_busy = busy;
    m_reflectorCombo->setEnabled(!busy && !m_connected);
    m_display->setStatus(status, kind);
    if (busy) m_connectButton->setState(ConnectButton::State::Changing);
    else m_connectButton->setState(m_connected ? ConnectButton::State::On : ConnectButton::State::Off);
    updateConnectButtonEnabled();
    emit stateChanged();
}

void YsfTab::setConnected(bool connected, const QString &status, DisplayPanel::Status kind) {
    m_connected = connected;
    m_connectedStatus = connected ? status : QString();
    m_vocoderDown = false;
    if (connected) resetThumbdvTiming();
    else clearVocoderShared();
    m_audioLevels->setRecordEnabled(connected);
    if (!connected) {
        stopRecording();
        m_audioLevels->setRecording(false);
    }
    m_connectButton->setText(connected ? "Disconnect" : "Connect");
    m_pttButton->setEnabled(connected);
    if (!connected) {
        m_pttButton->setChecked(false); // in case we disconnected mid-send
        m_display->setReceiving(false);
        m_rx.reset();
        m_sourceLabel->setStyleSheet(QString("color: %1;").arg(m_display->valueColor()));
    }
    setBusy(false, status, kind);
    updateLinkText();
}

void YsfTab::updateLinkText() {
    QString name = m_connected ? m_connectedName : selectedName();
    QString text = QString("—");
    if (!name.isEmpty()) {
        text = name;
        for (int row = 0; row < m_model->rowCount(); row++) {
            QModelIndex index = m_model->index(row, 0);
            if (m_model->data(index, YsfReflectorModel::NameRole).toString() == name) {
                text += "  (" + m_model->data(index, YsfReflectorModel::NumberRole).toString() + ")";
                break;
            }
        }
    }
    m_linkLabel->setText(text);
    m_linkLabel->setStyleSheet(
        QString("color: %1;").arg(m_connected ? m_display->valueColor() : m_display->dimColor()));
}

void YsfTab::clearStreamFields() {
    for (QLabel *label : {m_sourceLabel, m_destinationLabel, m_gatewayLabel, m_modeLabel, m_dgIdLabel})
        label->setText("—");
    m_timeLabel->setText(" ");
}

// Follows the audio both ways, as on the D-Star page.
void YsfTab::updateReceiving() {
    bool on = !m_rx.overEnded();
    if (on == m_display->receiving()) return;
    m_display->setReceiving(on);
    m_sourceLabel->setStyleSheet(QString("color: %1;").arg(on ? m_display->talkingColor() : m_display->valueColor()));
}

void YsfTab::setListStatus(const QString &text) {
    m_listStatus->setText(text);
    m_listStatus->setVisible(!text.isEmpty());
}

void YsfTab::updateVocoderStatus() {
    if (!m_connected || m_busy || !m_dv) return;
    checkThumbdvTiming(*m_dv, m_settings.thumbdvIsNetwork());
    checkVocoderShared(m_vocoder.get(), m_settings.thumbdvIsNetwork());
    bool down = !m_dv->isResponding();
    if (down == m_vocoderDown) return;
    m_vocoderDown = down;
    if (down) m_display->setStatus(m_connectedStatus + " — ThumbDV not responding", DisplayPanel::Status::Error);
    else m_display->setStatus(m_connectedStatus, DisplayPanel::Status::Connected);
}

bool YsfTab::isFavourite(const QString &name) const {
    for (int i = 0; i < m_favouritesList->count(); i++)
        if (m_favouritesList->item(i)->data(kFavouriteNameRole).toString() == name) return true;
    return false;
}

void YsfTab::addFavouriteItem(const QString &name) {
    if (name.isEmpty() || isFavourite(name)) return;
    auto *item = new QListWidgetItem("★  " + name);
    item->setData(kFavouriteNameRole, name);
    m_favouritesList->addItem(item);
}

void YsfTab::removeFavouriteItem(QListWidgetItem *item) {
    delete m_favouritesList->takeItem(m_favouritesList->row(item));
    saveFavourites();
    updateFavouriteStar();
}

void YsfTab::updateFavouriteStar() {
    if (!m_favouriteStar || !m_favouritesList) return; // a selection signal fired mid-construction
    QString name = selectedName();
    m_favouriteStar->setEnabled(!name.isEmpty());
    m_favouriteStar->setOn(!name.isEmpty() && isFavourite(name));
}

void YsfTab::selectFavourite(const QString &name) {
    if (!m_reflectorCombo->isEnabled()) return; // not while connected
    for (int row = 0; row < m_model->rowCount(); row++) {
        if (m_model->data(m_model->index(row, 0), YsfReflectorModel::NameRole).toString() == name) {
            m_reflectorCombo->setCurrentIndex(row);
            return;
        }
    }
    setListStatus(name + " isn't in the reflector list");
}

void YsfTab::loadFavourites() {
    QFile f(favouritesFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array()) {
        // Names; a test build briefly saved {reflector, dgid} objects.
        addFavouriteItem(v.isString() ? v.toString() : v.toObject()["reflector"].toString());
    }
}

void YsfTab::saveFavourites() const {
    QJsonArray array;
    for (int i = 0; i < m_favouritesList->count(); i++)
        array.append(m_favouritesList->item(i)->data(kFavouriteNameRole).toString());
    QFile f(favouritesFilePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(array).toJson(QJsonDocument::Indented));
}
