// Transport over GameNetworkingSockets (Valve, open source).
#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingsockets.h>

#include <cstdio>
#include <map>
#include <mutex>
#include <set>

#include "net/transport.h"

namespace sarac::net {
namespace {

class GnsTransport;

// GNS reports status changes through one global callback; it is routed to the transport that owns the connection
// (accepted connections via their listen socket, outgoing ones via the connection handle).
std::mutex gMutex;
std::map<HSteamListenSocket, GnsTransport*> gListeners;
std::map<HSteamNetConnection, GnsTransport*> gConnections;
int gInitCount = 0;

void onStatusChanged(SteamNetConnectionStatusChangedCallback_t* info);

class GnsTransport final : public Transport {
public:
  GnsTransport() : api_(SteamNetworkingSockets()) { group_ = api_->CreatePollGroup(); }

  ~GnsTransport() override {
    std::set<HSteamNetConnection> conns;
    {
      std::lock_guard lock(gMutex);
      conns = conns_;
      for (auto c : conns_) gConnections.erase(c);
      if (listen_ != k_HSteamListenSocket_Invalid) gListeners.erase(listen_);
    }
    for (auto c : conns) api_->CloseConnection(c, 0, "shutdown", true);
    if (listen_ != k_HSteamListenSocket_Invalid) api_->CloseListenSocket(listen_);
    api_->DestroyPollGroup(group_);
  }

  bool listen(uint16_t port, std::string* err) override {
    SteamNetworkingIPAddr addr;
    addr.Clear();
    addr.m_port = port;
    SteamNetworkingConfigValue_t opt;
    opt.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(onStatusChanged));
    std::lock_guard lock(gMutex);
    listen_ = api_->CreateListenSocketIP(addr, 1, &opt);
    if (listen_ == k_HSteamListenSocket_Invalid) {
      if (err) *err = "cannot listen on port " + std::to_string(port);
      return false;
    }
    gListeners[listen_] = this;
    return true;
  }

  uint16_t listenPort() const override {
    SteamNetworkingIPAddr addr;
    if (listen_ == k_HSteamListenSocket_Invalid || !api_->GetListenSocketAddress(listen_, &addr)) return 0;
    return addr.m_port;
  }

  ConnId connect(const std::string& address, std::string* err) override {
    SteamNetworkingIPAddr addr;
    addr.Clear();
    if (!addr.ParseString(address.c_str())) {
      if (err) *err = "invalid address '" + address + "'";
      return 0;
    }
    SteamNetworkingConfigValue_t opt;
    opt.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(onStatusChanged));
    std::lock_guard lock(gMutex);  // registered before the first callback can run
    const HSteamNetConnection c = api_->ConnectByIPAddress(addr, 1, &opt);
    if (c == k_HSteamNetConnection_Invalid) {
      if (err) *err = "cannot connect to '" + address + "'";
      return 0;
    }
    api_->SetConnectionPollGroup(c, group_);
    conns_.insert(c);
    gConnections[c] = this;
    return c;
  }

  bool send(ConnId c, const void* data, size_t size, Delivery d) override {
    const int flags = d == Delivery::Reliable ? k_nSteamNetworkingSend_Reliable : k_nSteamNetworkingSend_UnreliableNoNagle;
    return api_->SendMessageToConnection(c, data, static_cast<uint32>(size), flags, nullptr) == k_EResultOK;
  }

  void close(ConnId c, const std::string& reason) override {
    {
      std::lock_guard lock(gMutex);
      if (!conns_.erase(c)) return;
      gConnections.erase(c);
    }
    api_->CloseConnection(c, 0, reason.c_str(), true);
  }

  void poll(std::vector<Event>& out) override {
    api_->RunCallbacks();  // status changes of all transports; routed into their `pending_`
    {
      std::lock_guard lock(gMutex);
      for (auto& e : pending_) out.push_back(std::move(e));
      pending_.clear();
    }
    ISteamNetworkingMessage* msgs[64];
    for (;;) {
      const int n = api_->ReceiveMessagesOnPollGroup(group_, msgs, 64);
      if (n <= 0) break;
      for (int i = 0; i < n; ++i) {
        Event e;
        e.type = Event::Type::Message;
        e.conn = msgs[i]->m_conn;
        auto p = static_cast<const uint8_t*>(msgs[i]->m_pData);
        e.data.assign(p, p + msgs[i]->m_cbSize);
        out.push_back(std::move(e));
        msgs[i]->Release();
      }
    }
  }

  ConnStats stats(ConnId c) const override {
    ConnStats s;
    SteamNetConnectionRealTimeStatus_t st;
    if (api_->GetConnectionRealTimeStatus(c, &st, 0, nullptr) == k_EResultOK) {
      s.pingMs = st.m_nPing;
      s.quality = st.m_flConnectionQualityLocal;
      s.outBytesPerSec = st.m_flOutBytesPerSec;
      s.inBytesPerSec = st.m_flInBytesPerSec;
    }
    return s;
  }

  static std::string addressOf(const SteamNetworkingIPAddr& a) {
    char buf[SteamNetworkingIPAddr::k_cchMaxString];
    if (a.IsIPv4()) {
      a.ToString(buf, sizeof buf, false);
      return buf;
    }
    std::snprintf(buf, sizeof buf, "%02x%02x:%02x%02x:%02x%02x:%02x%02x::/64", a.m_ipv6[0], a.m_ipv6[1], a.m_ipv6[2],
                  a.m_ipv6[3], a.m_ipv6[4], a.m_ipv6[5], a.m_ipv6[6], a.m_ipv6[7]);
    return buf;
  }

  // called with gMutex held
  void statusChanged(SteamNetConnectionStatusChangedCallback_t* info) {
    const HSteamNetConnection c = info->m_hConn;
    switch (info->m_info.m_eState) {
      case k_ESteamNetworkingConnectionState_Connecting:
        if (info->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid && !conns_.count(c)) {
          if (api_->AcceptConnection(c) != k_EResultOK) {
            api_->CloseConnection(c, 0, "accept failed", false);
            return;
          }
          api_->SetConnectionPollGroup(c, group_);
          conns_.insert(c);
          gConnections[c] = this;
        }
        break;
      case k_ESteamNetworkingConnectionState_Connected:
        pending_.push_back({Event::Type::Connected, c, {}, addressOf(info->m_info.m_addrRemote)});
        break;
      case k_ESteamNetworkingConnectionState_ClosedByPeer:
      case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
        if (conns_.erase(c)) {
          gConnections.erase(c);
          // only connections that were reported as connected (or outgoing attempts) report a disconnect
          if (info->m_eOldState == k_ESteamNetworkingConnectionState_Connected ||
              info->m_info.m_hListenSocket == k_HSteamListenSocket_Invalid)
            pending_.push_back({Event::Type::Disconnected, c, {}, info->m_info.m_szEndDebug});
        }
        api_->CloseConnection(c, 0, nullptr, false);
        break;
      default:
        break;
    }
  }

private:
  ISteamNetworkingSockets* api_;
  HSteamListenSocket listen_ = k_HSteamListenSocket_Invalid;
  HSteamNetPollGroup group_ = k_HSteamNetPollGroup_Invalid;
  std::set<HSteamNetConnection> conns_;
  std::vector<Event> pending_;
};

void onStatusChanged(SteamNetConnectionStatusChangedCallback_t* info) {
  std::lock_guard lock(gMutex);
  GnsTransport* t = nullptr;
  if (auto it = gConnections.find(info->m_hConn); it != gConnections.end()) t = it->second;
  else if (auto il = gListeners.find(info->m_info.m_hListenSocket); il != gListeners.end()) t = il->second;
  if (t) t->statusChanged(info);
  else if (info->m_info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer ||
           info->m_info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally)
    SteamNetworkingSockets()->CloseConnection(info->m_hConn, 0, nullptr, false);
}

void debugOutput(ESteamNetworkingSocketsDebugOutputType, const char* msg) { std::fprintf(stderr, "[net] %s\n", msg); }

}  // namespace

bool initNetworking(std::string* err) {
  if (gInitCount++ > 0) return true;
  SteamNetworkingErrMsg msg;
  if (!GameNetworkingSockets_Init(nullptr, msg)) {
    --gInitCount;
    if (err) *err = msg;
    return false;
  }
  // Without certificates (no Steam backend) connections use unauthenticated encryption; account login happens in our
  // own protocol on top.
  SteamNetworkingUtils()->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 1);
  SteamNetworkingUtils()->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Warning, debugOutput);
  return true;
}

void shutdownNetworking() {
  if (gInitCount > 0 && --gInitCount == 0) GameNetworkingSockets_Kill();
}

std::unique_ptr<Transport> createTransport() { return std::make_unique<GnsTransport>(); }

}  // namespace sarac::net
