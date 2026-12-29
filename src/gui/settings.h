#pragma once

// Persisted GUI settings: our callsign/module identity, audio device
// names, and the ThumbDV serial device path. Stored as JSON (not
// QSettings/.ini) per the project's step-1 request -- a plain, readable,
// diffable file rather than a registry-style key store.

#include <QString>

struct GuiSettings {
    QString callsign = "ZL2MIM";
    QString suffix; // MYCALL2 header field, e.g. a device/purpose suffix -- blank by default
    // Which of the operator's D-Star terminals this app is: the letter in
    // the 8th byte of MY ("ZL2MIM P") and of the DExtra/DPlus login. DPlus
    // allows one login per name, so it must differ from the operator's
    // other radios and hotspots that link at the same time, and be one of
    // the callsign's registered terminals, or the login is read-only.
    QString moduleSuffix = "B";
    // Up to 20 characters sent with every D-Star transmission, shown on
    // other radios and on dashboards -- a radio's "TX message".
    QString txMessage;
    QString audioInputDevice = "default";
    QString audioOutputDevice = "default";
    // Where the ThumbDV is: a local serial device, or a remote one served
    // over UDP by AMBEServer 3000 (or any DVSwitch-style AMBEserver) on
    // another machine. Both sets of fields are kept so switching the mode
    // in Settings doesn't lose the other one.
    QString thumbdvMode = "serial"; // "serial" or "network"
    QString thumbdvDevice;          // serial mode: e.g. /dev/serial/by-id/...
    QString thumbdvHost;            // network mode: hostname or IPv4 address
    int thumbdvPort = 2460;         // AMBEServer's default UDP port

    // What SerialDV::DVController::open() takes: the serial path, or
    // "host:port" (which it routes to the UDP transport). Empty when the
    // chosen mode isn't filled in yet.
    QString thumbdvTarget() const;
    bool thumbdvIsNetwork() const { return thumbdvMode == "network"; }

    // Mic and speaker volume sliders on both protocol tabs (shared, so the
    // two tabs always agree), 0..100 with 50 = unity gain -- see
    // audio_gain.h. Adjusted live while communicating, unlike the device
    // choices above, so they're saved by the sliders themselves rather
    // than through the Settings dialog.
    int micVolume = 50;
    int speakerVolume = 50;
    // The Speaker box's Auto level box (see auto_level.h): evens out how
    // loud different stations are. Shared by both tabs, like the volumes.
    bool autoLevel = true;

    // The main window's mode switch (D-STAR / DMR / YSF): "dstar", "dmr"
    // or "ysf", to start in the mode last used.
    QString mode = "dstar";

    // DMR identity. The DMR ID is one per operator, so it's shared by every
    // network; each network has its own server and its own password (TGIF's
    // is a key generated in your TGIF account, not your BrandMeister
    // Hotspot Security password). Passwords are stored in the same plain
    // JSON file as everything else here (see settings.cpp's comment on why
    // JSON over QSettings).
    uint32_t dmrId = 0;

    // Which network the DMR tab last connected to / the Settings dialog
    // opens on: "brandmeister" or "tgif". Each network is tied to one
    // protocol -- BrandMeister is reached via Open DMR Terminal, TGIF via
    // Homebrew/MMDVM -- so there's no separate protocol setting.
    QString dmrNetwork = "brandmeister";

    // BrandMeister (Open DMR Terminal).
    QString bmServer; // hostname of one of its masters, e.g. "3101.master.brandmeister.network"
    QString bmPassword;

    // TGIF (Homebrew/MMDVM). Everything from tgifPassword down to dmrUrl is
    // Homebrew-only: the RPTC packet declares a virtual repeater, which Open
    // DMR Terminal has no equivalent of.
    QString tgifServer = "tgif.network";
    QString tgifPassword; // TGIF's "Hotspot Security Key": 16 digits, from your TGIF account's security page
    // Optional 2-digit suffix appended to dmrId to form the 9-digit repeater
    // ID declared to the master -- TGIF calls it the ESSID, and it's how more
    // than one hotspot/client can connect under the same DMR ID at once.
    // Blank = the plain 7-digit dmrId. A QString (not a number) so "00" stays
    // distinct from blank.
    QString dmrIdSuffix;

    // RPTC configuration fields -- mostly cosmetic/informational (shown on
    // the network's dashboard), but a real master (unlike xlxd's own minimal
    // RPTC handling) can reject RPTC outright over content it doesn't like
    // (see dmr_client.h's RepeaterConfig comment). The RF-only fields
    // (frequency, color code, time slot) are not settings at all -- they're
    // hardcoded in RepeaterConfig, since they mean nothing over IP.
    double dmrLatitude = 0.0;
    double dmrLongitude = 0.0;
    QString dmrLocation = "Unknown";
    QString dmrDescription = "DV3000Client";
    QString dmrUrl;

    static QString filePath();
    static GuiSettings load();
    bool save() const;
};
