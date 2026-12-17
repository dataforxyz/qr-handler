// Join the Wi-Fi network in a WIFI: QR code through libnm, following what
// `nmcli device wifi connect <ssid> password <pw>` does, without the password
// ever appearing in a command line.
//
// Kept free of Qt headers: GLib's headers use `signals` as an identifier.
#include "wifijoin.h"

// libnm declares some functions (nm-errors.h) without C++ linkage.
extern "C" {
#include <NetworkManager.h>
#include <nm-secret-agent-old.h>
#include <glib-unix.h>
}

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

// First-line messages the app translates (see src/i18n).
constexpr const char *ParseError = "Couldn't parse Wi-Fi QR";
constexpr const char *SecurityError = "Unsupported Wi-Fi QR security";
constexpr const char *SecurityMismatch = "This network's security does not match the QR code.";
constexpr const char *NoNetworkManager = "Install NetworkManager to join Wi-Fi.";
constexpr const char *NoDevice = "No Wi-Fi device found";
constexpr const char *NotFound = "Wi-Fi network not found";
constexpr const char *WrongPassword = "Check the Wi-Fi password and try again.";
constexpr const char *NotAllowed = "NetworkManager did not allow this connection.";
constexpr const char *NotSaved = "Connected, but the Wi-Fi network could not be saved.";
constexpr const char *Failed = "Could not connect to Wi-Fi.";

constexpr const char *SecuritySetting = NM_SETTING_WIRELESS_SECURITY_SETTING_NAME;
constexpr guint PollMs = 250;
constexpr gint64 ScanTimeoutUs = 15 * G_USEC_PER_SEC;
constexpr gint64 ActivateTimeoutUs = 60 * G_USEC_PER_SEC;
constexpr guint StopTimeoutS = 30;

struct WifiQr {
    std::string ssid;
    std::string password;
    std::string type;
    bool hidden = false;
};

std::string lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    return value;
}

void wipe(std::string &value)
{
    volatile char *bytes = value.data();
    for (size_t i = 0; i < value.size(); ++i)
        bytes[i] = 0;
    value.clear();
}

// The first `key:` field, split at unescaped ';' and with backslash escapes
// removed. Matches qr_field in the shell helper.
bool qrField(const std::string &body, char key, std::string &out)
{
    size_t start = 0;
    while (start < body.size()) {
        std::string field;
        size_t i = start;
        bool escaped = false;
        for (; i < body.size(); ++i) {
            const char c = body[i];
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == ';') {
                break;
            }
            field += c;
        }
        if (field.size() >= 2 && field[0] == key && field[1] == ':') {
            out.clear();
            for (size_t j = 2; j < field.size(); ++j) {
                if (field[j] == '\\' && j + 1 < field.size())
                    ++j;
                out += field[j];
            }
            wipe(field);
            return true;
        }
        wipe(field);
        start = i + 1;
    }
    return false;
}

bool parseWifiQr(const std::string &data, WifiQr &qr)
{
    if (data.size() < 5 || lower(data.substr(0, 5)) != "wifi:")
        return false;
    const std::string body = data.substr(5);
    std::string hidden;
    qrField(body, 'S', qr.ssid);
    qrField(body, 'P', qr.password);
    qrField(body, 'T', qr.type);
    qrField(body, 'H', hidden);
    qr.hidden = lower(hidden) == "true";
    return !qr.ssid.empty();
}

struct Join {
    GMainLoop *loop = nullptr;
    NMClient *client = nullptr;
    std::vector<NMDeviceWifi *> devices; // referenced
    std::vector<gint64> scanStart;       // LastScan of each device before our scan
    std::vector<int> scanState;          // ScanPending, ScanReplied or ScanDone
    NMDeviceWifi *device = nullptr;      // one of devices
    NMAccessPoint *ap = nullptr;         // referenced; null for a hidden network NM cannot see
    NMActiveConnection *active = nullptr;
    NMSecretAgentOld *agent = nullptr;
    WifiQr qr;
    std::string agentPath;
    bool created = false;
    bool activated = false;
    bool requested = false; // a profile update or activation request is in flight
    bool stopping = false;
    bool deactivating = false;
    bool sawSsid = false;
    gint64 deadline = 0;
    guint failReason = NM_DEVICE_STATE_REASON_NONE;
    gulong stateHandler = 0;
    int answers = 0;
    const char *error = nullptr;
};

enum { ScanPending, ScanReplied, ScanDone };

Join *current = nullptr; // for the secret agent and signal handlers

void finish(Join *join, const char *error)
{
    join->error = error;
    g_main_loop_quit(join->loop);
}

const char *errorMessage(const GError *error)
{
    if (g_error_matches(error, NM_MANAGER_ERROR, NM_MANAGER_ERROR_PERMISSION_DENIED)
        || g_error_matches(error, NM_SETTINGS_ERROR, NM_SETTINGS_ERROR_PERMISSION_DENIED))
        return NotAllowed;
    return Failed;
}

// ---- security --------------------------------------------------------------

// Whether joining the AP takes a password or other credential. Enhanced Open
// (OWE) encrypts without one, so it counts as open.
bool apSecured(NMAccessPoint *ap)
{
    const auto wpa = nm_access_point_get_wpa_flags(ap);
    const auto rsn = nm_access_point_get_rsn_flags(ap);
    const auto keys = wpa | rsn;
    const auto owe = NM_802_11_AP_SEC_KEY_MGMT_OWE | NM_802_11_AP_SEC_KEY_MGMT_OWE_TM;
    const auto credentials = NM_802_11_AP_SEC_KEY_MGMT_PSK | NM_802_11_AP_SEC_KEY_MGMT_SAE
                             | NM_802_11_AP_SEC_KEY_MGMT_802_1X | NM_802_11_AP_SEC_KEY_MGMT_EAP_SUITE_B_192;
    if ((keys & owe) && !(keys & credentials))
        return false;
    return (nm_access_point_get_flags(ap) & NM_802_11_AP_FLAGS_PRIVACY) || keys != NM_802_11_AP_SEC_NONE;
}

bool apWep(NMAccessPoint *ap)
{
    return (nm_access_point_get_flags(ap) & NM_802_11_AP_FLAGS_PRIVACY)
           && nm_access_point_get_wpa_flags(ap) == NM_802_11_AP_SEC_NONE
           && nm_access_point_get_rsn_flags(ap) == NM_802_11_AP_SEC_NONE;
}

bool apPersonal(NMAccessPoint *ap)
{
    const auto wpa = nm_access_point_get_wpa_flags(ap);
    const auto rsn = nm_access_point_get_rsn_flags(ap);
    return (wpa & NM_802_11_AP_SEC_KEY_MGMT_PSK) || (rsn & NM_802_11_AP_SEC_KEY_MGMT_PSK)
           || (rsn & NM_802_11_AP_SEC_KEY_MGMT_SAE);
}

bool wantsPassword(const Join *join)
{
    return !join->qr.password.empty() && (join->ap ? apSecured(join->ap) : true);
}

// Whether an AP can be joined with the QR: an open QR needs an open (or OWE)
// AP, WEP needs WEP, WPA needs WPA-Personal or WPA3-Personal, and SAE needs
// WPA3-Personal.
bool apFitsQr(NMAccessPoint *ap, const WifiQr &qr)
{
    const std::string type = lower(qr.type);
    if (type == "nopass" || (type.empty() && qr.password.empty()))
        return !apSecured(ap);
    if (type == "wep")
        return apWep(ap);
    if (type == "sae")
        return nm_access_point_get_rsn_flags(ap) & NM_802_11_AP_SEC_KEY_MGMT_SAE;
    if (type == "wpa")
        return apPersonal(ap);
    return apWep(ap) || apPersonal(ap);
}

// The same check for a saved profile of a hidden network NetworkManager cannot
// see: a client (not hotspot) profile whose security fits the QR.
bool profileFitsQr(NMConnection *connection, const WifiQr &qr)
{
    NMSettingWireless *wireless = nm_connection_get_setting_wireless(connection);
    const char *mode = wireless ? nm_setting_wireless_get_mode(wireless) : nullptr;
    if (!wireless || (mode && g_strcmp0(mode, NM_SETTING_WIRELESS_MODE_INFRA) != 0))
        return false;
    auto *security = nm_connection_get_setting_wireless_security(connection);
    const char *keyMgmt = security ? nm_setting_wireless_security_get_key_mgmt(security) : nullptr;
    const std::string key = keyMgmt ? keyMgmt : "";
    const std::string type = lower(qr.type);
    if (type == "nopass" || (type.empty() && qr.password.empty()))
        return key.empty() || key == "owe";
    if (type == "wep")
        return key == "none";
    if (type == "wpa" || type == "sae")
        return key == "wpa-psk" || key == "sae";
    return key == "none" || key == "wpa-psk" || key == "sae";
}

// Put the QR password in the connection the way `nmcli device wifi connect
// ... password` does: a WEP key when the network uses WEP, otherwise the PSK.
void setPassword(Join *join, NMConnection *connection, bool keyMgmt)
{
    auto *security = nm_connection_get_setting_wireless_security(connection);
    if (!security) {
        security = NM_SETTING_WIRELESS_SECURITY(nm_setting_wireless_security_new());
        nm_connection_add_setting(connection, NM_SETTING(security));
    }
    const std::string type = lower(join->qr.type);
    const char *password = join->qr.password.c_str();
    const bool wep = join->ap ? apWep(join->ap) : type == "wep";
    if (wep) {
        const bool key = nm_utils_wep_key_valid(password, NM_WEP_KEY_TYPE_KEY);
        nm_setting_wireless_security_set_wep_key(
            security, nm_setting_wireless_security_get_wep_tx_keyidx(security), password);
        g_object_set(security, NM_SETTING_WIRELESS_SECURITY_WEP_KEY_TYPE,
                     key ? NM_WEP_KEY_TYPE_KEY : NM_WEP_KEY_TYPE_PASSPHRASE, nullptr);
    } else if (!join->ap || apPersonal(join->ap)) {
        g_object_set(security, NM_SETTING_WIRELESS_SECURITY_PSK, password, nullptr);
    }
    // Without an AP to complete the profile from, say how to use the key.
    if (keyMgmt)
        g_object_set(security, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT,
                     wep ? "none" : type == "sae" ? "sae" : "wpa-psk", nullptr);
}

// ---- secret agent ----------------------------------------------------------
// NetworkManager asks agents for a password when a profile keeps it elsewhere
// (a keyring, or not saved) or when the saved one failed. Answer with the QR's
// password for the profile being joined, once; everything else is declined.

struct QrAgent {
    NMSecretAgentOld parent;
};
struct QrAgentClass {
    NMSecretAgentOldClass parent;
};
G_DEFINE_TYPE(QrAgent, qr_agent, NM_TYPE_SECRET_AGENT_OLD)

void agentGetSecrets(NMSecretAgentOld *agent, NMConnection *connection, const char *path, const char *setting,
                     const char **, NMSecretAgentGetSecretsFlags, NMSecretAgentOldGetSecretsFunc callback,
                     gpointer data)
{
    Join *join = current;
    if (join && !join->agentPath.empty() && join->agentPath == path && g_strcmp0(setting, SecuritySetting) == 0
        && join->answers++ == 0 && wantsPassword(join)) {
        g_autoptr(NMConnection) copy = nm_simple_connection_new_clone(connection);
        setPassword(join, copy, false);
        callback(agent, connection, nm_connection_to_dbus(copy, NM_CONNECTION_SERIALIZE_WITH_SECRETS), nullptr,
                 data);
        return;
    }
    g_autoptr(GError) error =
        g_error_new_literal(NM_SECRET_AGENT_ERROR, NM_SECRET_AGENT_ERROR_NO_SECRETS, "No secrets");
    callback(agent, connection, nullptr, error, data);
}

void agentCancel(NMSecretAgentOld *, const char *, const char *) {}

// This agent stores nothing. Decline saves and deletes so NetworkManager hands
// them to the user's real agent (a keyring) instead of stopping here.
GError *notStored()
{
    return g_error_new_literal(NM_SECRET_AGENT_ERROR, NM_SECRET_AGENT_ERROR_FAILED, "Not stored by this agent");
}

void agentSave(NMSecretAgentOld *agent, NMConnection *connection, const char *,
               NMSecretAgentOldSaveSecretsFunc callback, gpointer data)
{
    g_autoptr(GError) error = notStored();
    callback(agent, connection, error, data);
}

void agentDelete(NMSecretAgentOld *agent, NMConnection *connection, const char *,
                 NMSecretAgentOldDeleteSecretsFunc callback, gpointer data)
{
    g_autoptr(GError) error = notStored();
    callback(agent, connection, error, data);
}

void qr_agent_init(QrAgent *) {}

void qr_agent_class_init(QrAgentClass *klass)
{
    auto *agent = NM_SECRET_AGENT_OLD_CLASS(klass);
    agent->get_secrets = agentGetSecrets;
    agent->cancel_get_secrets = agentCancel;
    agent->save_secrets = agentSave;
    agent->delete_secrets = agentDelete;
}

void startAgent(Join *join, const char *path)
{
    join->agentPath = path ? path : "";
    if (join->agent)
        return;
    // Registration finishes before init returns; a failure only means no agent.
    join->agent = static_cast<NMSecretAgentOld *>(
        g_initable_new(qr_agent_get_type(), nullptr, nullptr, NM_SECRET_AGENT_OLD_IDENTIFIER,
                       "org.dataforxyz.qr-handler", nullptr));
}

// ---- activation ------------------------------------------------------------

void stopActivation(Join *join, const char *error);

void persisted(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GVariant) ret =
        nm_remote_connection_update2_finish(NM_REMOTE_CONNECTION(source), result, nullptr);
    // Joined either way; an unsaved profile lasts until it disconnects.
    finish(static_cast<Join *>(data), ret ? nullptr : NotSaved);
}

// A profile added for this join starts volatile, so NetworkManager discards it
// if the join fails or is stopped. Save it, with its password, once connected.
void persist(Join *join)
{
    NMRemoteConnection *remote = nm_active_connection_get_connection(join->active);
    if (!join->created || !remote) {
        finish(join, nullptr);
        return;
    }
    g_autoptr(NMConnection) copy = nm_simple_connection_new_clone(NM_CONNECTION(remote));
    if (wantsPassword(join))
        setPassword(join, copy, false);
    nm_remote_connection_update2(remote, nm_connection_to_dbus(copy, NM_CONNECTION_SERIALIZE_ALL),
                                 NM_SETTINGS_UPDATE2_FLAG_TO_DISK, nullptr, nullptr, persisted, join);
}

const char *failureMessage(Join *join)
{
    guint reason = join->failReason;
    if (reason == NM_DEVICE_STATE_REASON_NONE)
        reason = nm_device_get_state_reason(NM_DEVICE(join->device));
    switch (reason) {
    case NM_DEVICE_STATE_REASON_NO_SECRETS:
    case NM_DEVICE_STATE_REASON_SUPPLICANT_DISCONNECT:
    case NM_DEVICE_STATE_REASON_SUPPLICANT_TIMEOUT:
        return WrongPassword;
    case NM_DEVICE_STATE_REASON_SSID_NOT_FOUND:
        return NotFound;
    default:
        return Failed;
    }
}

void deviceStateChanged(NMDevice *, guint state, guint, guint reason, gpointer data)
{
    // Keep the reason: by the next poll the device may be disconnected again.
    if (state == NM_DEVICE_STATE_FAILED)
        static_cast<Join *>(data)->failReason = reason;
}

gboolean watchActivation(gpointer data)
{
    auto *join = static_cast<Join *>(data);
    if (join->stopping)
        return G_SOURCE_REMOVE; // never save a join that is being stopped
    const auto state = nm_active_connection_get_state(join->active);
    if (state == NM_ACTIVE_CONNECTION_STATE_ACTIVATED) {
        join->activated = true;
        persist(join);
        return G_SOURCE_REMOVE;
    }
    if (state >= NM_ACTIVE_CONNECTION_STATE_DEACTIVATING) {
        finish(join, failureMessage(join));
        return G_SOURCE_REMOVE;
    }
    if (g_get_monotonic_time() > join->deadline) {
        stopActivation(join, failureMessage(join));
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

void activated(GObject *, GAsyncResult *result, gpointer data)
{
    auto *join = static_cast<Join *>(data);
    g_autoptr(GError) error = nullptr;
    join->requested = false;
    join->active = join->created
        ? nm_client_add_and_activate_connection2_finish(join->client, result, nullptr, &error)
        : nm_client_activate_connection_finish(join->client, result, &error);
    if (join->stopping) {
        stopActivation(join, nullptr);
        return;
    }
    if (!join->active) {
        finish(join, errorMessage(error));
        return;
    }
    if (NMRemoteConnection *remote = nm_active_connection_get_connection(join->active))
        join->agentPath = nm_object_get_path(NM_OBJECT(remote));
    join->deadline = g_get_monotonic_time() + ActivateTimeoutUs;
    if (watchActivation(join) == G_SOURCE_CONTINUE)
        g_timeout_add(PollMs, watchActivation, join);
}

void deactivated(GObject *source, GAsyncResult *result, gpointer data)
{
    nm_client_deactivate_connection_finish(NM_CLIENT(source), result, nullptr);
    g_main_loop_quit(static_cast<Join *>(data)->loop);
}

gboolean giveUp(gpointer data)
{
    g_main_loop_quit(static_cast<Join *>(data)->loop);
    return G_SOURCE_REMOVE;
}

// Give up on a join that has not connected, so NetworkManager does not keep
// trying in the background (a volatile profile is then removed with it). Once
// connected, the join is done and only saving remains, so let that finish.
void stopActivation(Join *join, const char *error)
{
    if (join->activated)
        return;
    if (!join->stopping) {
        join->stopping = true;
        join->error = error;
        g_timeout_add_seconds(StopTimeoutS, giveUp, join);
    }
    if (join->requested || join->deactivating)
        return; // updated() or activated() calls back here once answered
    if (join->active) {
        join->deactivating = true;
        nm_client_deactivate_connection_async(join->client, join->active, nullptr, deactivated, join);
    } else {
        g_main_loop_quit(join->loop);
    }
}

gboolean stopped(gpointer data)
{
    stopActivation(static_cast<Join *>(data), Failed);
    return G_SOURCE_REMOVE;
}

void activate(Join *join, NMRemoteConnection *connection)
{
    const char *apPath = join->ap ? nm_object_get_path(NM_OBJECT(join->ap)) : nullptr;
    startAgent(join, nm_object_get_path(NM_OBJECT(connection)));
    join->requested = true;
    nm_client_activate_connection_async(join->client, NM_CONNECTION(connection), NM_DEVICE(join->device), apPath,
                                        nullptr, activated, join);
}

void updated(GObject *source, GAsyncResult *result, gpointer data)
{
    auto *join = static_cast<Join *>(data);
    g_autoptr(GError) error = nullptr;
    g_autoptr(GVariant) ret = nm_remote_connection_update2_finish(NM_REMOTE_CONNECTION(source), result, &error);
    join->requested = false;
    if (join->stopping) {
        stopActivation(join, nullptr); // stopped before activating: nothing to undo
        return;
    }
    if (!ret) {
        finish(join, errorMessage(error));
        return;
    }
    activate(join, NM_REMOTE_CONNECTION(source));
}

bool profileFits(Join *join, NMConnection *connection)
{
    if (join->ap)
        return nm_access_point_connection_valid(join->ap, connection);
    // A hidden network NetworkManager cannot see: match the saved SSID, mode and
    // security instead.
    NMSettingWireless *wireless = nm_connection_get_setting_wireless(connection);
    GBytes *ssid = wireless ? nm_setting_wireless_get_ssid(wireless) : nullptr;
    gsize size = 0;
    const auto *bytes = ssid ? static_cast<const char *>(g_bytes_get_data(ssid, &size)) : nullptr;
    return bytes && std::string(bytes, size) == join->qr.ssid && profileFitsQr(connection, join->qr);
}

void connect(Join *join)
{
    join->stateHandler = g_signal_connect(join->device, "state-changed", G_CALLBACK(deviceStateChanged), join);

    // Reuse the first saved profile NetworkManager says fits this device and AP,
    // as nmcli does, rather than any profile with the same name.
    NMRemoteConnection *existing = nullptr;
    const GPtrArray *available = nm_device_get_available_connections(NM_DEVICE(join->device));
    for (guint i = 0; available && i < available->len; ++i) {
        auto *candidate = NM_REMOTE_CONNECTION(g_ptr_array_index(available, i));
        if (profileFits(join, NM_CONNECTION(candidate))) {
            existing = candidate;
            break;
        }
    }

    if (existing) {
        if (!wantsPassword(join)) {
            activate(join, existing);
            return;
        }
        // Save the QR's password into the profile first, so it replaces a stale
        // one, and block autoconnect so the old secret is not retried meanwhile.
        g_autoptr(NMConnection) copy = nm_simple_connection_new_clone(NM_CONNECTION(existing));
        setPassword(join, copy, false);
        join->requested = true; // a stop waits for this, then skips activating
        nm_remote_connection_update2(existing, nm_connection_to_dbus(copy, NM_CONNECTION_SERIALIZE_ALL),
                                     NM_SETTINGS_UPDATE2_FLAG_BLOCK_AUTOCONNECT, nullptr, nullptr, updated, join);
        return;
    }

    g_autoptr(NMConnection) partial = nm_simple_connection_new();
    if (join->qr.hidden || !join->ap) {
        auto *wireless = NM_SETTING_WIRELESS(nm_setting_wireless_new());
        g_autoptr(GBytes) ssid = g_bytes_new(join->qr.ssid.data(), join->qr.ssid.size());
        g_object_set(wireless, NM_SETTING_WIRELESS_SSID, ssid, NM_SETTING_WIRELESS_HIDDEN,
                     join->qr.hidden ? TRUE : FALSE, nullptr);
        nm_connection_add_setting(partial, NM_SETTING(wireless));
    }
    if (wantsPassword(join))
        setPassword(join, partial, !join->ap);
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "persist", g_variant_new_string("volatile"));
    join->created = true;
    startAgent(join, nullptr);
    join->requested = true;
    nm_client_add_and_activate_connection2(join->client, partial, NM_DEVICE(join->device),
                                           join->ap ? nm_object_get_path(NM_OBJECT(join->ap)) : nullptr,
                                           g_variant_builder_end(&options), nullptr, activated, join);
}

// ---- scanning --------------------------------------------------------------

NMAccessPoint *findAp(Join *join, NMDeviceWifi *device)
{
    NMAccessPoint *best = nullptr;
    const GPtrArray *aps = nm_device_wifi_get_access_points(device);
    for (guint i = 0; aps && i < aps->len; ++i) {
        auto *ap = NM_ACCESS_POINT(g_ptr_array_index(aps, i));
        GBytes *bytes = nm_access_point_get_ssid(ap);
        gsize size = 0;
        const auto *data = bytes ? static_cast<const char *>(g_bytes_get_data(bytes, &size)) : nullptr;
        if (!data || std::string(data, size) != join->qr.ssid)
            continue;
        join->sawSsid = true;
        if (!apFitsQr(ap, join->qr))
            continue;
        if (!best || nm_access_point_get_strength(ap) > nm_access_point_get_strength(best))
            best = ap;
    }
    return best;
}

// NetworkManager answers a scan request once the scan is queued; the scan is
// done when the adapter's LastScan moves on.
bool scansFinished(Join *join)
{
    for (size_t i = 0; i < join->devices.size(); ++i) {
        if (join->scanState[i] == ScanReplied && nm_device_wifi_get_last_scan(join->devices[i]) != join->scanStart[i])
            join->scanState[i] = ScanDone;
        if (join->scanState[i] != ScanDone)
            return false;
    }
    return true;
}

gboolean waitForAp(gpointer data)
{
    auto *join = static_cast<Join *>(data);
    for (NMDeviceWifi *device : join->devices) {
        if (NMAccessPoint *ap = findAp(join, device)) {
            join->device = device;
            join->ap = NM_ACCESS_POINT(g_object_ref(ap));
            connect(join);
            return G_SOURCE_REMOVE;
        }
    }
    // Results can arrive after LastScan changes (iwd), so keep looking until the
    // deadline. A hidden network that no adapter's scan revealed is joined by name.
    if (g_get_monotonic_time() < join->deadline && !(join->qr.hidden && scansFinished(join)))
        return G_SOURCE_CONTINUE;
    if (join->qr.hidden && !join->sawSsid) {
        join->device = join->devices.front();
        connect(join);
    } else {
        finish(join, join->sawSsid ? SecurityMismatch : NotFound);
    }
    return G_SOURCE_REMOVE;
}

void scanRequested(GObject *source, GAsyncResult *result, gpointer data)
{
    auto *join = static_cast<Join *>(data);
    // A refused scan (one just ran, or iwd declining a directed scan) brings no
    // new results, but leaves the current ones to look through.
    const bool accepted = nm_device_wifi_request_scan_finish(NM_DEVICE_WIFI(source), result, nullptr);
    for (size_t i = 0; i < join->devices.size(); ++i)
        if (join->devices[i] == NM_DEVICE_WIFI(source))
            join->scanState[i] = accepted ? ScanReplied : ScanDone;
}

void scan(Join *join)
{
    join->deadline = g_get_monotonic_time() + ScanTimeoutUs;
    for (NMDeviceWifi *device : join->devices) {
        join->scanStart.push_back(nm_device_wifi_get_last_scan(device));
        join->scanState.push_back(ScanPending);
        GVariantBuilder options;
        g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
        if (join->qr.hidden) {
            // Probe for the SSID directly, since a hidden network does not announce it.
            GVariantBuilder ssids;
            g_variant_builder_init(&ssids, G_VARIANT_TYPE("aay"));
            g_variant_builder_add_value(&ssids, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, join->qr.ssid.data(),
                                                                          join->qr.ssid.size(), 1));
            g_variant_builder_add(&options, "{sv}", "ssids", g_variant_builder_end(&ssids));
        }
        nm_device_wifi_request_scan_options_async(device, g_variant_builder_end(&options), nullptr, scanRequested,
                                                  join);
    }
    g_timeout_add(PollMs, waitForAp, join);
}

} // namespace

int wifiJoinMain()
{
    // The app may exit before the join does; then the result has nowhere to go.
    std::signal(SIGPIPE, SIG_IGN);
    std::string data{std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()};
    Join join;
    const bool parsed = parseWifiQr(data, join.qr);
    wipe(data);
    if (!parsed) {
        std::fprintf(stderr, "%s\n", ParseError);
        return 1;
    }
    const std::string type = lower(join.qr.type);
    if (!type.empty() && type != "wpa" && type != "wep" && type != "sae" && type != "nopass") {
        std::fprintf(stderr, "%s\n", SecurityError);
        return 1;
    }
    if (type == "nopass")
        wipe(join.qr.password);

    join.client = nm_client_new(nullptr, nullptr);
    if (!join.client || !nm_client_get_nm_running(join.client)) {
        std::fprintf(stderr, "%s\n", NoNetworkManager);
        g_clear_object(&join.client);
        return 1;
    }

    // A connected Wi-Fi adapter first, then any other managed one. Hold
    // references: libnm drops objects from its cache when devices go away.
    const GPtrArray *all = nm_client_get_devices(join.client);
    for (int pass = 0; pass < 2; ++pass) {
        for (guint i = 0; all && i < all->len; ++i) {
            auto *device = NM_DEVICE(g_ptr_array_index(all, i));
            if (!NM_IS_DEVICE_WIFI(device) || nm_device_get_state(device) == NM_DEVICE_STATE_UNMANAGED)
                continue;
            if ((nm_device_get_state(device) == NM_DEVICE_STATE_ACTIVATED) == (pass == 0))
                join.devices.push_back(NM_DEVICE_WIFI(g_object_ref(device)));
        }
    }
    if (join.devices.empty()) {
        std::fprintf(stderr, "%s\n", NoDevice);
        g_object_unref(join.client);
        return 1;
    }
    join.device = join.devices.front();

    current = &join;
    join.loop = g_main_loop_new(nullptr, FALSE);
    // Closing the window or Ctrl+C: stop a join that has not connected yet.
    g_unix_signal_add(SIGTERM, stopped, &join);
    g_unix_signal_add(SIGINT, stopped, &join);
    scan(&join);
    g_main_loop_run(join.loop);
    current = nullptr;

    wipe(join.qr.password);
    if (join.stateHandler)
        g_signal_handler_disconnect(join.device, join.stateHandler);
    if (join.agent) {
        nm_secret_agent_old_destroy(join.agent);
        g_object_unref(join.agent);
    }
    g_clear_object(&join.active);
    g_clear_object(&join.ap);
    for (NMDeviceWifi *device : join.devices)
        g_object_unref(device);
    g_main_loop_unref(join.loop);
    g_object_unref(join.client);
    if (join.error) {
        std::fprintf(stderr, "%s\n", join.error);
        return join.error == NotSaved ? 0 : 1;
    }
    return 0;
}
