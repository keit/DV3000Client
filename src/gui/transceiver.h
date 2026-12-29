#pragma once

// The pieces of the transceiver layout the protocol pages share, after the
// macOS app's single window: the mode switch at the top of the controls
// sidebar, the Connect button with its lamp, the favourite star, and the
// radio's display (RX/TX lamps, mode title, protocol-specific fields, and
// the status line as a tile at the bottom).
//
// The display is dark in a dark desktop theme and a pale, backlit-LCD
// blue-grey in a light one (black clashed with the light window), so it
// sets its own text colours rather than inheriting the palette's.

#include <atomic>
#include <chrono>

#include <QFrame>
#include <QPushButton>
#include <QToolButton>
#include <QWidget>

class QButtonGroup;
class QLabel;
class QVBoxLayout;

// An RX or TX lamp: a dot that lights up in its colour, and its label.
class Lamp : public QWidget {
    Q_OBJECT
public:
    Lamp(const QString &label, const QColor &color, QWidget *parent = nullptr);
    void setOn(bool on);
    bool isOn() const { return m_on; }
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_label;
    QColor m_color;
    bool m_on = false;
};

// D-STAR / DMR / YSF, as segmented buttons. Owned by MainWindow and moved
// into whichever page is showing (ProtocolTab::modeSwitchSlot()).
class ModeSwitch : public QWidget {
    Q_OBJECT
public:
    explicit ModeSwitch(QWidget *parent = nullptr);
    // "dstar", "dmr" or "ysf"; doesn't emit modeChanged().
    void setMode(const QString &mode);
    QString mode() const;
    // Locked while a session is up or changing: disconnect to change mode.
    void setLocked(bool locked);

signals:
    void modeChanged(const QString &mode);

private:
    QButtonGroup *m_group;
};

// Connect/Disconnect with a lamp: grey when disconnected, orange while
// connecting or disconnecting, green when connected.
class ConnectButton : public QPushButton {
    Q_OBJECT
public:
    enum class State { Off, Changing, On };
    explicit ConnectButton(QWidget *parent = nullptr);
    void setState(State state);
};

// ☆ / ★: adds the current pick to the favourites, or removes it.
class FavouriteStar : public QToolButton {
    Q_OBJECT
public:
    explicit FavouriteStar(QWidget *parent = nullptr);
    void setOn(bool on);
    bool isOn() const { return m_on; }

private:
    bool m_on = false;
};

// The radio's display. Each page fills fieldsLayout() with its own rows,
// using the label/value helpers below so all three look the same.
class DisplayPanel : public QFrame {
    Q_OBJECT
public:
    enum class Status { Idle, Busy, Connected, Error };

    DisplayPanel(const QString &modeTitle, QWidget *parent = nullptr);

    QVBoxLayout *fieldsLayout() const { return m_fields; }

    // The RX lamp, and a green border round the display while it's lit.
    void setReceiving(bool on);
    void setTransmitting(bool on);
    bool receiving() const;
    // The status tile: grey when disconnected, orange while connecting,
    // green when connected, red on an error.
    void setStatus(const QString &text, Status status);
    QString statusText() const;

    // A field's name ("RPT1:"), in the display's accent colour.
    QLabel *fieldLabel(const QString &text) const;
    // A field's value, monospaced; scale is relative to the window font.
    QLabel *value(double scale = 1.15, bool bold = false) const;
    // Secondary text (e.g. the time under the callsign).
    QLabel *secondary(double scale = 1.15) const;
    // A thin rule across the display.
    QWidget *line() const;
    // Text colour for a value: normal, or dimmed (not connected yet), or
    // the "talking" green.
    QString valueColor() const;
    QString dimColor() const;
    QString talkingColor() const;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    Lamp *m_rx;
    Lamp *m_tx;
    QVBoxLayout *m_fields;
    QLabel *m_status;
};

// When the display's RX lamp is lit: from a received header until half a
// second after the over's last frame -- or 3 s after a header that no
// audio followed. frame() is called from the network thread, the rest on
// the GUI thread.
class RxActivity {
public:
    static long long nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
    void frame() { m_lastFrameMs.store(nowMs()); }
    void header() { m_headerMs = nowMs(); }
    // No over in progress until the next header() (the call shown was
    // cleared, or the session ended).
    void reset() { m_headerMs = -1; }
    // True once the over that header() started has ended. Not final: a
    // frame arriving after a pause mid-over makes it false again.
    bool overEnded() const {
        if (m_headerMs < 0) return true;
        long long now = nowMs(), last = m_lastFrameMs.load();
        // The header comes before the over's first frame: until one
        // arrives, the last frame is the previous over's (or none).
        return last >= m_headerMs ? now - last > 500 : now - m_headerMs > 3000;
    }

private:
    std::atomic<long long> m_lastFrameMs{0};
    long long m_headerMs = -1; // GUI thread only
};
