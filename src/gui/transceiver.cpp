#include "transceiver.h"

#include <QButtonGroup>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QVBoxLayout>

#include "theme.h"

namespace {
QColor rxColor() { return theme::dark() ? QColor("#4caf50") : QColor("#1e9e3e"); }

QFont scaledFont(double scale, bool bold, bool mono) {
    QFont font = mono ? QFontDatabase::systemFont(QFontDatabase::FixedFont) : QFont();
    font.setPointSizeF(QFont().pointSizeF() * scale);
    font.setBold(bold);
    return font;
}

QString colorCss(const QColor &c) { return c.name(QColor::HexArgb); }

// A lamp's dot as an icon, for the Connect button.
QIcon dotIcon(const QColor &color, bool glow) {
    const int size = 16;
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    if (glow) {
        QColor halo = color;
        halo.setAlpha(80);
        p.setBrush(halo);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QRectF(1, 1, size - 2, size - 2));
    }
    p.setBrush(color);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QRectF(3.5, 3.5, size - 7, size - 7));
    return QIcon(pixmap);
}
} // namespace

// ---- Lamp

Lamp::Lamp(const QString &label, const QColor &color, QWidget *parent)
    : QWidget(parent), m_label(label), m_color(color) {
    QFont font = scaledFont(1.5, true, false);
    setFont(font);
}

void Lamp::setOn(bool on) {
    if (on == m_on) return;
    m_on = on;
    update();
}

QSize Lamp::sizeHint() const {
    QFontMetrics fm(font());
    return {fm.height() + 8 + fm.horizontalAdvance(m_label), fm.height() + 4};
}

void Lamp::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QFontMetrics fm(font());
    double d = fm.height() * 0.55;
    QRectF dot(4, (height() - d) / 2, d, d);
    if (m_on) {
        QColor halo = m_color;
        halo.setAlpha(70);
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(dot.adjusted(-4, -4, 4, 4));
    }
    QColor off = theme::dark() ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 40);
    p.setPen(Qt::NoPen);
    p.setBrush(m_on ? m_color : off);
    p.drawEllipse(dot);
    QColor text = m_on ? m_color : (theme::dark() ? QColor(255, 255, 255, 110) : QColor(0, 0, 0, 110));
    p.setPen(text);
    p.drawText(QRectF(dot.right() + 8, 0, width(), height()), Qt::AlignVCenter | Qt::AlignLeft, m_label);
}

// ---- ModeSwitch

ModeSwitch::ModeSwitch(QWidget *parent) : QWidget(parent), m_group(new QButtonGroup(this)) {
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    const char *modes[][2] = {{"dstar", "D-STAR"}, {"dmr", "DMR"}, {"ysf", "YSF"}};
    QString checked = theme::dark() ? "background-color: #2f6fb3; color: white;"
                                    : "background-color: #2f78c4; color: white;";
    QString base = theme::dark() ? "background-color: #3a3d42; color: #e6e9ee;"
                                 : "background-color: #f4f5f6; color: #1a1f26;";
    QString border = theme::dark() ? "#55595f" : "#9aa0a6";
    for (int i = 0; i < 3; i++) {
        auto *button = new QPushButton(modes[i][1]);
        button->setCheckable(true);
        button->setProperty("mode", modes[i][0]);
        button->setMinimumHeight(button->sizeHint().height());
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setFocusPolicy(Qt::TabFocus);
        QString radius = i == 0 ? "border-top-left-radius: 5px; border-bottom-left-radius: 5px;"
                         : i == 2 ? "border-top-right-radius: 5px; border-bottom-right-radius: 5px;"
                                  : "";
        QString left = i == 0 ? "" : "border-left: none;";
        button->setStyleSheet(QString("QPushButton { %1 border: 1px solid %2; %3 %4 padding: 4px 6px; font-weight: bold; }"
                                      "QPushButton:checked { %5 }"
                                      "QPushButton:disabled { color: gray; }"
                                      "QPushButton:checked:disabled { %5 color: #d0d8e0; }")
                                  .arg(base, border, radius, left, checked));
        m_group->addButton(button, i);
        layout->addWidget(button);
    }
    m_group->setExclusive(true);
    m_group->button(0)->setChecked(true);
    connect(m_group, &QButtonGroup::idClicked, this, [this](int) { emit modeChanged(mode()); });
}

void ModeSwitch::setMode(const QString &mode) {
    for (QAbstractButton *button : m_group->buttons())
        if (button->property("mode").toString() == mode) button->setChecked(true);
}

QString ModeSwitch::mode() const {
    QAbstractButton *button = m_group->checkedButton();
    return button ? button->property("mode").toString() : QString("dstar");
}

void ModeSwitch::setLocked(bool locked) {
    for (QAbstractButton *button : m_group->buttons()) button->setEnabled(!locked);
    setToolTip(locked ? "Disconnect to change mode" : QString());
}

// ---- ConnectButton

ConnectButton::ConnectButton(QWidget *parent) : QPushButton("Connect", parent) {
    setMinimumHeight(qRound(sizeHint().height() * 1.4));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setState(State::Off);
}

void ConnectButton::setState(State state) {
    switch (state) {
    case State::Off:
        setIcon(dotIcon(theme::dark() ? QColor(255, 255, 255, 70) : QColor(0, 0, 0, 70), false));
        break;
    case State::Changing:
        setIcon(dotIcon(QColor("#ff9800"), false));
        break;
    case State::On:
        setIcon(dotIcon(QColor("#4caf50"), true));
        break;
    }
}

// ---- FavouriteStar

FavouriteStar::FavouriteStar(QWidget *parent) : QToolButton(parent) {
    setAutoRaise(true);
    QFont font = this->font();
    font.setPointSizeF(font.pointSizeF() * 1.4);
    setFont(font);
    setOn(false);
}

void FavouriteStar::setOn(bool on) {
    m_on = on;
    setText(on ? "\u2605" : "\u2606");
    setStyleSheet(on ? "QToolButton { color: #f5b301; }" : "");
    setToolTip(on ? "Remove from favourites" : "Add to favourites");
}

// ---- DisplayPanel

DisplayPanel::DisplayPanel(const QString &modeTitle, QWidget *parent) : QFrame(parent) {
    setMinimumWidth(380);
    m_rx = new Lamp("RX", rxColor());
    m_tx = new Lamp("TX", QColor("#ff9800"));
    auto *title = new QLabel(modeTitle);
    title->setFont(scaledFont(2.0, true, false));
    title->setStyleSheet(QString("color: %1;").arg(theme::dark() ? "#66bfff" : "#1a61b8"));
    title->setAlignment(Qt::AlignCenter);

    auto *top = new QHBoxLayout;
    top->addWidget(m_rx);
    top->addStretch();
    top->addWidget(title);
    top->addStretch();
    top->addWidget(m_tx);

    m_fields = new QVBoxLayout;
    m_fields->setContentsMargins(0, 0, 0, 0);
    m_fields->setSpacing(6);

    m_status = new QLabel;
    m_status->setWordWrap(true);
    m_status->setFont(scaledFont(1.3, true, false));
    // Long statuses (a DPlus refusal) wrap rather than widen the window.
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setMinimumHeight(QFontMetrics(m_status->font()).height() * 2 + 20);
    setStatus("Disconnected.", Status::Idle);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 18);
    layout->setSpacing(10);
    layout->addLayout(top);
    layout->addWidget(line());
    layout->addLayout(m_fields);
    layout->addStretch(1);
    layout->addWidget(m_status);
}

void DisplayPanel::setReceiving(bool on) {
    if (on == m_rx->isOn()) return;
    m_rx->setOn(on);
    update(); // the border
}

void DisplayPanel::setTransmitting(bool on) { m_tx->setOn(on); }

bool DisplayPanel::receiving() const { return m_rx->isOn(); }

void DisplayPanel::setStatus(const QString &text, Status status) {
    QColor color;
    QString icon;
    switch (status) {
    case Status::Idle:
        color = theme::dark() ? QColor("#9aa0a6") : QColor("#5f6368");
        icon = "\u25CB"; // ○
        break;
    case Status::Busy:
        color = theme::dark() ? QColor("#ffb74d") : QColor("#b36b00");
        icon = "\u27F3"; // ⟳
        break;
    case Status::Connected:
        color = theme::dark() ? QColor("#66d17a") : QColor("#1e8e3e");
        icon = "\u2714"; // ✔
        break;
    case Status::Error:
        color = theme::dark() ? QColor("#ff6e6e") : QColor("#d32f2f");
        icon = "\u26A0"; // ⚠
        break;
    }
    QColor fill = color, edge = color;
    fill.setAlpha(38);
    edge.setAlpha(100);
    m_status->setText(icon + "  " + text);
    m_status->setProperty("plainText", text);
    m_status->setStyleSheet(QString("QLabel { color: %1; background-color: %2; border: 1px solid %3;"
                                    "  border-radius: 9px; padding: 8px 14px; }")
                                .arg(color.name(), colorCss(fill), colorCss(edge)));
}

QString DisplayPanel::statusText() const { return m_status->property("plainText").toString(); }

QString DisplayPanel::valueColor() const { return theme::dark() ? "#e6e9ee" : "#1a1f26"; }
QString DisplayPanel::dimColor() const { return theme::dark() ? "#8a9099" : "#6b7480"; }
QString DisplayPanel::talkingColor() const { return theme::dark() ? "#4caf50" : "#0d8c33"; }

QLabel *DisplayPanel::fieldLabel(const QString &text) const {
    auto *label = new QLabel(text);
    label->setFont(scaledFont(1.05, true, false));
    label->setStyleSheet(QString("color: %1;").arg(theme::dark() ? "#5aa9e6" : "#2a66ad"));
    label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return label;
}

QLabel *DisplayPanel::value(double scale, bool bold) const {
    auto *label = new QLabel("\u2014");
    label->setFont(scaledFont(scale, bold, true));
    label->setStyleSheet(QString("color: %1;").arg(valueColor()));
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

QLabel *DisplayPanel::secondary(double scale) const {
    auto *label = new QLabel(" ");
    label->setFont(scaledFont(scale, false, false));
    label->setStyleSheet(QString("color: %1;").arg(dimColor()));
    return label;
}

QWidget *DisplayPanel::line() const {
    auto *rule = new QWidget;
    rule->setFixedHeight(1);
    rule->setStyleSheet(theme::dark() ? "background-color: rgba(255,255,255,30);" : "background-color: rgba(0,0,0,38);");
    return rule;
}

void DisplayPanel::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
    QLinearGradient gradient(r.topLeft(), r.bottomLeft());
    if (theme::dark()) {
        gradient.setColorAt(0, QColor(20, 26, 33));
        gradient.setColorAt(1, QColor(8, 10, 15));
    } else {
        gradient.setColorAt(0, QColor(240, 245, 250));
        gradient.setColorAt(1, QColor(222, 232, 242));
    }
    QPainterPath path;
    path.addRoundedRect(r, 14, 14);
    p.fillPath(path, gradient);
    QPen pen;
    if (m_rx->isOn()) {
        QColor c = QColor(talkingColor());
        c.setAlpha(180);
        pen = QPen(c, 2);
    } else {
        pen = QPen(theme::dark() ? QColor(255, 255, 255, 31) : QColor(0, 0, 0, 38), 1);
    }
    p.setPen(pen);
    p.drawPath(path);
}
