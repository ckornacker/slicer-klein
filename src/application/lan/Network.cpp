// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-FileCopyrightText: 2026 Nino Bondonno
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
#include "Network.hpp"
#include <libsoup/soup.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <algorithm>
#include <chrono>
#include <set>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace SlicerKlein::App::Lan {
using namespace std::chrono_literals;
void check_cancelled(GCancellable* stop)
{
    if (g_cancellable_is_cancelled(stop))
        throw Problem{Error::Cancelled};
}

std::vector<std::string> discover(GCancellable* stop)
{
    // One link-local request. Ignore LOCATION headers and only use the datagram source.
    constexpr char search[]               = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
                                            "MAN: \"ssdp:discover\"\r\nMX: 1\r\nST: ac:3dprinter:\r\n\r\n";
    g_autoptr(GSocket) socket             = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_DATAGRAM, G_SOCKET_PROTOCOL_UDP, nullptr);
    g_autoptr(GSocketAddress) destination = g_inet_socket_address_new_from_string("239.255.255.250", 1900);
    require(socket);
    g_socket_set_multicast_ttl(socket, 1);
    require(g_socket_send_to(socket, destination, search, sizeof(search) - 1, stop, nullptr) > 0);
    g_socket_set_blocking(socket, false);
    std::set<std::string> hosts;
    auto                  end = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    for (int count = 0; count < 64 && hosts.size() < 16; ++count) {
        auto left = end - g_get_monotonic_time();
        if (left <= 0 || !g_socket_condition_timed_wait(socket, G_IO_IN, left, stop, nullptr))
            break;
        char packet[2048];
        g_autoptr(GSocketAddress) peer = nullptr;
        auto n                         = g_socket_receive_from(socket, &peer, packet, sizeof packet, stop, nullptr);
        if (n < 0 || !peer)
            break;
        auto             source = G_INET_SOCKET_ADDRESS(peer);
        g_autofree char* host   = g_inet_address_to_string(g_inet_socket_address_get_address(source));
        if (candidate(host, g_inet_socket_address_get_port(source), std::string(packet, n)))
            hosts.insert(host);
    }
    return {hosts.begin(), hosts.end()};
}

std::string local_ip(const std::string& host)
{
    // A connected UDP socket selects the route without sending a datagram.
    g_autoptr(GSocket) socket        = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_DATAGRAM, G_SOCKET_PROTOCOL_UDP, nullptr);
    g_autoptr(GSocketAddress) remote = g_inet_socket_address_new_from_string(host.c_str(), 18910);
    require(socket && remote && g_socket_connect(socket, remote, nullptr, nullptr));
    g_autoptr(GSocketAddress) address = g_socket_get_local_address(socket, nullptr);
    require(address);
    g_autofree char* ip = g_inet_address_to_string(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(address)));
    require(private_ip(ip) || (host == "127.0.0.1" && host == ip));
    return ip;
}

namespace {
Json request(SoupSession* session, const char* method, const std::string& url, GCancellable* stop)
{
    g_autoptr(SoupMessage) message = soup_message_new(method, url.c_str());
    require(message);
    soup_message_add_flags(message, SOUP_MESSAGE_NO_REDIRECT);
    if (method == std::string_view("POST"))
        soup_message_headers_set_content_length(soup_message_get_request_headers(message), 0);
    g_autoptr(GInputStream) body = soup_session_send(session, message, stop, nullptr);
    require(body && soup_message_get_status(message) == 200);
    std::string bytes;
    char        buffer[8192];
    for (;;) {
        auto n = g_input_stream_read(body, buffer, sizeof buffer, stop, nullptr);
        require(n >= 0 && bytes.size() + n <= 65536);
        if (!n)
            break;
        bytes.append(buffer, n);
    }
    auto doc = parse(bytes);
    require(doc.is_object());
    return doc;
}

Json credentials(const Json& response, const std::string& token)
{
    require(member(response, "code") == 200);
    auto& data = response.at("data");
    auto  iv   = field(data, "token");
    require(member(data, "token").is_string());
    iv.resize(16, '\0');
    auto               encoded = field(data, "info");
    gsize              length  = 0;
    g_autofree guchar* bytes   = g_base64_decode(encoded.c_str(), &length);
    require(length && length % 16 == 0);
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::vector<unsigned char>                                      plain(length + EVP_MAX_BLOCK_LENGTH);
    int                                                             size = 0, tail = 0;
    require(ctx &&
            EVP_DecryptInit_ex(ctx.get(), EVP_aes_128_cbc(), nullptr, reinterpret_cast<const unsigned char*>(token.data() + 16),
                               reinterpret_cast<const unsigned char*>(iv.data())) == 1 &&
            EVP_DecryptUpdate(ctx.get(), plain.data(), &size, bytes, length) == 1 &&
            EVP_DecryptFinal_ex(ctx.get(), plain.data() + size, &tail) == 1);
    auto result = parse({reinterpret_cast<const char*>(plain.data()), static_cast<size_t>(size + tail)});
    OPENSSL_cleanse(plain.data(), plain.size());
    require(result.is_object());
    return result;
}

void check(int result) { require(result == MOSQ_ERR_SUCCESS); }
} // namespace

static Connection handshake(const std::string& host, GCancellable* stop)
{
    g_autoptr(SoupSession) session = soup_session_new();
    soup_session_set_timeout(session, 5);
    soup_session_set_proxy_resolver(session, nullptr);
    auto root = "http://" + host + ":18910/";
    auto info = request(session, "GET", root + "info", stop);
    auto mode = field(info, "ctrlType");
    require(mode != "cloud", Error::Cloud);
    auto token = field(info, "token");
    require(mode == "lan" && token.size() == 32 &&
            std::all_of(token.begin(), token.end(), [](unsigned char c) { return c > 0 && c < 128; }));
    auto ctrl = field(info, "ctrlInfoUrl");
    require(ctrl == root + "ctrl" || ctrl.rfind(root + "ctrl?", 0) == 0);
    require(ctrl.find_first_of("#\r\n") == std::string::npos && ctrl.find('\0') == std::string::npos);
    auto model = info.at("modelId");
    auto id    = model.is_number_integer() ? model.dump() : field(info, "modelId");
    require(!id.empty() && id.size() <= 10 && id.find_first_not_of("0123456789") == std::string::npos);
    auto timestamp = std::to_string(g_get_real_time() / 1000);
    auto nonce     = random_id(6);
    auto signature = checksum(checksum(token.substr(0, 16), true) + timestamp + nonce, true);
    auto url = ctrl + (ctrl.find('?') == std::string::npos ? "?" : "&") + "ts=" + timestamp + "&nonce=" + nonce + "&sign=" + signature +
               "&did=" + random_id(32);
    auto auth   = credentials(request(session, "POST", url, stop), token);
    auto broker = field(auth, "broker");
    // Never follow a different broker address. Both advertised schemes require TLS.
    if (!broker.empty() && broker.back() == '/')
        broker.pop_back();
    auto base = broker.rfind("mqtts://", 0) == 0 ? "mqtts://" + host : "mqtt://" + host;
    require(broker == base || broker == base + ":9883");
    Connection
        c{host, field(info, "modelName"), id, field(info, "cn"), field(auth, "deviceId"), field(auth, "username"), field(auth, "password")};
    for (auto& text : {c.username, c.password, c.device})
        require(!text.empty() && text.size() <= 2048 && text.find('\0') == std::string::npos);
    require(c.device.find_first_of("/+#") == std::string::npos);
    if (c.identity.empty())
        c.identity = field(info, "usn");
    if (c.identity.empty())
        c.identity = c.device;
    return c;
}

namespace {
struct Library
{
    Library() { check(mosquitto_lib_init()); }
    ~Library() { mosquitto_lib_cleanup(); }
};

std::string certificate(mosquitto* m)
{
    auto          ssl = static_cast<SSL*>(mosquitto_ssl_get(m));
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned      length = 0;
    auto          cert   = ssl ? SSL_get0_peer_certificate(ssl) : nullptr;
    require(cert && X509_digest(cert, EVP_sha256(), digest, &length) == 1);
    g_autofree char* pin = g_base64_encode(digest, length);
    return pin;
}
} // namespace

void Session::ClientDeleter::operator()(mosquitto* client) const
{
    mosquitto_disconnect(client);
    // A DISCONNECT packet cannot be written while the TLS handshake is
    // incomplete. Wake the reader before joining even if the peer stalls.
    if (handshake_socket >= 0) {
        shutdown(handshake_socket, SHUT_RD);
        close(handshake_socket);
    }
    mosquitto_loop_stop(client, false);
    mosquitto_destroy(client);
}

Session::Session(const std::string& address, GCancellable* stop)
{
    static Library library;
    check_cancelled(stop);
    auto c = handshake(address, stop);
    check_cancelled(stop);
    auto suffix = c.model_id + "/" + c.device + "/";
    incoming    = "anycubic/anycubicCloud/v1/printer/public/" + suffix;
    outgoing    = "anycubic/anycubicCloud/v1/web/printer/" + suffix;
    client.reset(mosquitto_new(("klein-" + random_id(14)).c_str(), true, this));
    auto m = client.get();
    require(m);
    check(mosquitto_username_pw_set(m, c.username.c_str(), c.password.c_str()));
    check(mosquitto_int_option(m, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V311));
    // The local broker has a per-printer self-signed certificate. Bind its
    // fingerprint to the reviewed device for this session only.
#ifdef __APPLE__
    // The OpenSSL build prefix need not exist on the user's Mac.
    check(mosquitto_tls_set(m, "/etc/ssl/cert.pem", nullptr, nullptr, nullptr, nullptr));
#else
    check(mosquitto_tls_set(m, nullptr, X509_get_default_cert_dir(), nullptr, nullptr, nullptr));
#endif
    check(mosquitto_tls_opts_set(m, SSL_VERIFY_NONE, "tlsv1.2", nullptr));
    // A disconnected session is terminal. Stop libmosquitto's automatic reconnect
    // loop before it can establish a new, unreviewed connection.
    check(mosquitto_reconnect_delay_set(m, 60, 60, false));
    mosquitto_disconnect_callback_set(m, [](mosquitto* client, void* self, int rc) {
        auto& box = static_cast<Session*>(self)->inbox;
        {
            std::lock_guard lock(box.mutex);
            box.failed = true;
        }
        box.changed.notify_one();
        if (rc)
            mosquitto_disconnect(client);
    });
    mosquitto_connect_callback_set(m, [](mosquitto* client, void* self, int result) {
        auto&           box = static_cast<Session*>(self)->inbox;
        std::lock_guard lock(box.mutex);
        try {
            require(!result && box.pin.empty());
            box.pin = certificate(client);
        } catch (...) {
            box.failed = true;
        }
        box.changed.notify_one();
    });
    mosquitto_message_callback_set(m, [](mosquitto*, void* self, const mosquitto_message* message) {
        auto&           s = *static_cast<Session*>(self);
        std::lock_guard lock(s.inbox.mutex);
        try {
            s.receive(*message);
        } catch (...) {
            s.inbox.failed = true;
        }
        s.inbox.changed.notify_one();
    });
    check(mosquitto_connect_async(m, address.c_str(), 9883, 60));
    auto& socket = client.get_deleter().handshake_socket;
    socket       = fcntl(mosquitto_socket(m), F_DUPFD_CLOEXEC, 0);
    require(socket >= 0);
    check(mosquitto_loop_start(m));
    auto deadline = Clock::now() + 8s;
    {
        std::unique_lock lock(inbox.mutex);
        while (inbox.pin.empty() && !inbox.failed) {
            check_cancelled(stop);
            require(Clock::now() < deadline);
            inbox.changed.wait_for(lock, 50ms);
        }
        require(!inbox.failed);
        reports = std::make_unique<State>(c, inbox.pin);
    }
    close(socket);
    socket = -1;
    check(mosquitto_subscribe(m, nullptr, (incoming + "#").c_str(), 0));
    for (auto kind : {"info", "tempature", "multiColorBox", "peripherie", "extfilbox", "print", "light"})
        query(kind);
    // Let optional reports arrive once, at discovery. Commands reuse this connection.
    auto settle = Clock::now() + 2500ms;
    while (Clock::now() < settle || (!reports->info_count && Clock::now() < deadline)) {
        check_cancelled(stop);
        poll();
    }
    require(reports->info_count);
}

Session::~Session() = default;

void Session::receive(const mosquitto_message& message)
{
    if (message.retain || message.payloadlen <= 0 || message.payloadlen > 256 * 1024)
        return;
    std::string topic = message.topic;
    if (topic.rfind(incoming, 0) != 0)
        return;
    auto kind = topic.substr(incoming.size());
    kind      = kind.substr(0, kind.find('/'));
    require(inbox.packets.size() < 64);
    inbox.packets.emplace_back(kind, std::string(static_cast<const char*>(message.payload), message.payloadlen));
}

void Session::poll(int milliseconds)
{
    decltype(inbox.packets) packets;
    {
        std::unique_lock lock(inbox.mutex);
        inbox.changed.wait_for(lock, std::chrono::milliseconds(milliseconds), [&] { return inbox.failed || !inbox.packets.empty(); });
        require(!inbox.failed);
        packets.swap(inbox.packets);
    }
    for (const auto& [kind, bytes] : packets)
        reports->apply(kind, parse(bytes));
}

void Session::refresh(GCancellable* stop, const PrintRequest* print)
{
    // Do not authorize a command from cached status, a partial update or an old task ID.
    poll(0);
    check_cancelled(stop);
    auto project  = reports->project_count;
    auto boxes    = reports->boxes_count;
    auto holder   = reports->holder_count;
    bool external = print && print->targets.size() == 1 && !print->targets.front();
    query("info");
    if (print)
        query(external ? "extfilbox" : "multiColorBox");
    auto end = Clock::now() + 3s;
    while (Clock::now() < end) {
        check_cancelled(stop);
        poll();
        if (reports->project_count == project)
            continue;
        // Some machines have no external spool sensor. If one was detected,
        // require a new report from it, just as for ACE slots.
        if (!print || (external ? reports->holder_count != holder : reports->boxes_count != boxes))
            return;
    }
    require(reports->project_count != project);
    require(external && !holder, Error::Filament);
}

void Session::publish(const std::string& kind, const Json& packet)
{
    {
        std::lock_guard lock(inbox.mutex);
        require(!inbox.failed);
    }
    auto bytes = packet.dump();
    check(mosquitto_publish(client.get(), nullptr, (outgoing + kind).c_str(), bytes.size(), bytes.data(), 0, false));
}

void Session::query(const std::string& kind)
{
    publish(kind, {{"type", kind}, {"action", kind == "multiColorBox" ? "getInfo" : "query"}, {"data", Json::object()}});
}

void Session::command(const std::string& kind, const std::string& action, const Json& data)
{
    g_autofree char* id = g_uuid_string_random();
    publish(kind, {{"type", kind}, {"action", action}, {"msgid", std::string(id)}, {"timestamp", g_get_real_time() / 1000}, {"data", data}});
}
} // namespace SlicerKlein::App::Lan
