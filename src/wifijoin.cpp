// Kept free of Qt headers: GLib's headers use `signals` as an identifier.
#include "wifijoin.h"

// libnm declares some functions (nm-errors.h) without C++ linkage.
extern "C" {
#include <NetworkManager.h>
}

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

// First-line messages the app translates (see src/i18n).
constexpr const char *ParseError = "Couldn't parse Wi-Fi QR";
constexpr const char *SecurityError = "Unsupported Wi-Fi QR security";
constexpr const char *NoNetworkManager = "Install NetworkManager to join Wi-Fi.";
constexpr const char *NoDevice = "No Wi-Fi device found";
constexpr const char *NotFound = "Wi-Fi network not found";
constexpr const char *WrongPassword = "Check the Wi-Fi password and try again.";
constexpr const char *NotAllowed = "NetworkManager did not allow this connection.";
constexpr const char *Failed = "Could not connect to Wi-Fi.";

constexpr guint PollMs = 250;
constexpr gint64 ScanTimeoutUs = 10 * G_USEC_PER_SEC;
constexpr gint64 ActivateTimeoutUs = 60 * G_USEC_PER_SEC;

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
                field += c;
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
                field += c;
            } else if (c == ';') {
                break;
            } else {
                field += c;
            }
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
    std::vector<NMDeviceWifi *> devices;
    NMDeviceWifi *device = nullptr;
    NMAccessPoint *ap = nullptr;
    NMActiveConnection *active = nullptr;
    WifiQr qr;
    bool created = false;
    bool scanFinished = false;
    gint64 lastScan = 0;
    gint64 deadline = 0;
    const char *error = nullptr;
};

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

NMAccessPoint *findAp(NMDeviceWifi *device, const std::string &ssid)
{
    NMAccessPoint *best = nullptr;
    const GPtrArray *aps = nm_device_wifi_get_access_points(device);
    for (guint i = 0; aps && i < aps->len; ++i) {
        auto *ap = NM_ACCESS_POINT(g_ptr_array_index(aps, i));
        GBytes *bytes = nm_access_point_get_ssid(ap);
        if (!bytes)
            continue;
        gsize size = 0;
        const auto *data = static_cast<const char *>(g_bytes_get_data(bytes, &size));
        if (std::string(data, size) != ssid)
            continue;
        if (!best || nm_access_point_get_strength(ap) > nm_access_point_get_strength(best))
            best = ap;
    }
    return best;
}

bool needsPassword(NMAccessPoint *ap)
{
    const auto flags = nm_access_point_get_flags(ap);
    const auto wpa = nm_access_point_get_wpa_flags(ap);
    const auto rsn = nm_access_point_get_rsn_flags(ap);
    const auto owe = NM_802_11_AP_SEC_KEY_MGMT_OWE | NM_802_11_AP_SEC_KEY_MGMT_OWE_TM;
    return (flags & NM_802_11_AP_FLAGS_PRIVACY)
           || (wpa != NM_802_11_AP_SEC_NONE && !(wpa & owe))
           || (rsn != NM_802_11_AP_SEC_NONE && !(rsn & owe));
}

// Put the QR password in the connection the way `nmcli device wifi connect
// ... password` does: WEP keys when the AP has no WPA/RSN, otherwise the PSK.
void setPassword(NMConnection *connection, NMAccessPoint *ap, const std::string &password)
{
    auto *security = nm_connection_get_setting_wireless_security(connection);
    if (!security) {
        security = NM_SETTING_WIRELESS_SECURITY(nm_setting_wireless_security_new());
        nm_connection_add_setting(connection, NM_SETTING(security));
    }
    const auto wpa = nm_access_point_get_wpa_flags(ap);
    const auto rsn = nm_access_point_get_rsn_flags(ap);
    if (wpa == NM_802_11_AP_SEC_NONE && rsn == NM_802_11_AP_SEC_NONE) {
        const bool key = nm_utils_wep_key_valid(password.c_str(), NM_WEP_KEY_TYPE_KEY);
        nm_setting_wireless_security_set_wep_key(
            security, nm_setting_wireless_security_get_wep_tx_keyidx(security), password.c_str());
        g_object_set(security, NM_SETTING_WIRELESS_SECURITY_WEP_KEY_TYPE,
                     key ? NM_WEP_KEY_TYPE_KEY : NM_WEP_KEY_TYPE_PASSPHRASE, nullptr);
    } else if ((wpa & NM_802_11_AP_SEC_KEY_MGMT_PSK) || (rsn & NM_802_11_AP_SEC_KEY_MGMT_PSK)
               || (rsn & NM_802_11_AP_SEC_KEY_MGMT_SAE)) {
        g_object_set(security, NM_SETTING_WIRELESS_SECURITY_PSK, password.c_str(), nullptr);
    }
}

void persisted(GObject *source, GAsyncResult *result, gpointer data)
{
    // The network is joined either way; a profile that failed to save stays
    // usable until it disconnects.
    g_autoptr(GVariant) ret = nm_remote_connection_update2_finish(NM_REMOTE_CONNECTION(source), result, nullptr);
    finish(static_cast<Join *>(data), nullptr);
}

// A profile added for this join starts volatile, so NetworkManager discards it
// if the join fails or this process is stopped. Save it once it has connected.
void persist(Join *join)
{
    NMRemoteConnection *remote = nm_active_connection_get_connection(join->active);
    if (!join->created || !remote) {
        finish(join, nullptr);
        return;
    }
    g_autoptr(NMConnection) copy = nm_simple_connection_new_clone(NM_CONNECTION(remote));
    if (!join->qr.password.empty() && needsPassword(join->ap))
        setPassword(copy, join->ap, join->qr.password);
    nm_remote_connection_update2(remote, nm_connection_to_dbus(copy, NM_CONNECTION_SERIALIZE_ALL),
                                 NM_SETTINGS_UPDATE2_FLAG_TO_DISK, nullptr, nullptr, persisted, join);
}

gboolean watchActivation(gpointer data)
{
    auto *join = static_cast<Join *>(data);
    const auto state = nm_active_connection_get_state(join->active);
    if (state == NM_ACTIVE_CONNECTION_STATE_ACTIVATED) {
        persist(join);
        return G_SOURCE_REMOVE;
    }
    if (state >= NM_ACTIVE_CONNECTION_STATE_DEACTIVATING || g_get_monotonic_time() > join->deadline) {
        switch (nm_device_get_state_reason(NM_DEVICE(join->device))) {
        case NM_DEVICE_STATE_REASON_NO_SECRETS:
        case NM_DEVICE_STATE_REASON_SUPPLICANT_DISCONNECT:
        case NM_DEVICE_STATE_REASON_SUPPLICANT_TIMEOUT:
            finish(join, WrongPassword);
            break;
        case NM_DEVICE_STATE_REASON_SSID_NOT_FOUND:
            finish(join, NotFound);
            break;
        default:
            finish(join, Failed);
        }
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

void activated(GObject *, GAsyncResult *result, gpointer data)
{
    auto *join = static_cast<Join *>(data);
    g_autoptr(GError) error = nullptr;
    join->active = join->created
        ? nm_client_add_and_activate_connection2_finish(join->client, result, nullptr, &error)
        : nm_client_activate_connection_finish(join->client, result, &error);
    if (!join->active) {
        finish(join, errorMessage(error));
        return;
    }
    join->deadline = g_get_monotonic_time() + ActivateTimeoutUs;
    if (watchActivation(join) == G_SOURCE_CONTINUE)
        g_timeout_add(PollMs, watchActivation, join);
}

void updated(GObject *source, GAsyncResult *result, gpointer data)
{
    auto *join = static_cast<Join *>(data);
    g_autoptr(GError) error = nullptr;
    g_autoptr(GVariant) ret = nm_remote_connection_update2_finish(NM_REMOTE_CONNECTION(source), result, &error);
    if (!ret) {
        finish(join, errorMessage(error));
        return;
    }
    nm_client_activate_connection_async(join->client, NM_CONNECTION(source), NM_DEVICE(join->device),
                                        nm_object_get_path(NM_OBJECT(join->ap)), nullptr, activated, join);
}

void connect(Join *join)
{
    // Reuse the first saved profile NetworkManager says fits this device and AP,
    // as nmcli does, rather than any profile with the same name.
    NMRemoteConnection *existing = nullptr;
    const GPtrArray *available = nm_device_get_available_connections(NM_DEVICE(join->device));
    for (guint i = 0; available && i < available->len; ++i) {
        auto *candidate = NM_REMOTE_CONNECTION(g_ptr_array_index(available, i));
        if (nm_access_point_connection_valid(join->ap, NM_CONNECTION(candidate))) {
            existing = candidate;
            break;
        }
    }
    const bool password = !join->qr.password.empty() && needsPassword(join->ap);
    const char *apPath = nm_object_get_path(NM_OBJECT(join->ap));

    if (existing) {
        if (!password) {
            nm_client_activate_connection_async(join->client, NM_CONNECTION(existing), NM_DEVICE(join->device),
                                                apPath, nullptr, activated, join);
            return;
        }
        // Save the QR's password into the profile first, so it replaces a stale
        // one, and block autoconnect so the old secret is not retried meanwhile.
        g_autoptr(NMConnection) copy = nm_simple_connection_new_clone(NM_CONNECTION(existing));
        setPassword(copy, join->ap, join->qr.password);
        nm_remote_connection_update2(existing, nm_connection_to_dbus(copy, NM_CONNECTION_SERIALIZE_ALL),
                                     NM_SETTINGS_UPDATE2_FLAG_BLOCK_AUTOCONNECT, nullptr, nullptr, updated, join);
        return;
    }

    g_autoptr(NMConnection) partial = nm_simple_connection_new();
    if (join->qr.hidden) {
        auto *wireless = NM_SETTING_WIRELESS(nm_setting_wireless_new());
        g_autoptr(GBytes) ssid = g_bytes_new(join->qr.ssid.data(), join->qr.ssid.size());
        g_object_set(wireless, NM_SETTING_WIRELESS_SSID, ssid, NM_SETTING_WIRELESS_HIDDEN, TRUE, nullptr);
        nm_connection_add_setting(partial, NM_SETTING(wireless));
    }
    if (password)
        setPassword(partial, join->ap, join->qr.password);
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "persist", g_variant_new_string("volatile"));
    join->created = true;
    nm_client_add_and_activate_connection2(join->client, partial, NM_DEVICE(join->device), apPath,
                                           g_variant_builder_end(&options), nullptr, activated, join);
}

gboolean waitForScan(gpointer data)
{
    auto *join = static_cast<Join *>(data);
    const bool scanned = join->scanFinished || nm_device_wifi_get_last_scan(join->device) != join->lastScan;
    if (!scanned && g_get_monotonic_time() < join->deadline)
        return G_SOURCE_CONTINUE;
    for (NMDeviceWifi *device : join->devices) {
        if ((join->ap = findAp(device, join->qr.ssid))) {
            join->device = device;
            connect(join);
            return G_SOURCE_REMOVE;
        }
    }
    finish(join, NotFound);
    return G_SOURCE_REMOVE;
}

void scanRequested(GObject *source, GAsyncResult *result, gpointer data)
{
    // A refused scan (one just ran) still leaves usable results.
    if (!nm_device_wifi_request_scan_finish(NM_DEVICE_WIFI(source), result, nullptr))
        static_cast<Join *>(data)->scanFinished = true;
}

void scan(Join *join)
{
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
    join->lastScan = nm_device_wifi_get_last_scan(join->device);
    join->deadline = g_get_monotonic_time() + ScanTimeoutUs;
    nm_device_wifi_request_scan_options_async(join->device, g_variant_builder_end(&options), nullptr,
                                              scanRequested, join);
    g_timeout_add(PollMs, waitForScan, join);
}

} // namespace

int wifiJoinMain()
{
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
        return 1;
    }

    // A connected Wi-Fi adapter first, then any other managed one.
    const GPtrArray *all = nm_client_get_devices(join.client);
    for (int pass = 0; pass < 2; ++pass) {
        for (guint i = 0; all && i < all->len; ++i) {
            auto *device = NM_DEVICE(g_ptr_array_index(all, i));
            if (!NM_IS_DEVICE_WIFI(device) || nm_device_get_state(device) == NM_DEVICE_STATE_UNMANAGED)
                continue;
            if ((nm_device_get_state(device) == NM_DEVICE_STATE_ACTIVATED) == (pass == 0))
                join.devices.push_back(NM_DEVICE_WIFI(device));
        }
    }
    if (join.devices.empty()) {
        std::fprintf(stderr, "%s\n", NoDevice);
        g_object_unref(join.client);
        return 1;
    }
    join.device = join.devices.front();

    join.loop = g_main_loop_new(nullptr, FALSE);
    scan(&join);
    g_main_loop_run(join.loop);

    wipe(join.qr.password);
    if (join.active)
        g_object_unref(join.active);
    g_main_loop_unref(join.loop);
    g_object_unref(join.client);
    if (join.error) {
        std::fprintf(stderr, "%s\n", join.error);
        return 1;
    }
    return 0;
}
