// One friends-only lobby per helper; stdout is reserved for the BRT/1 protocol.
#include <winsock2.h>
#include <ws2ipdef.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include "integrations/steam/steam_vpn_bridge.h"
#include "integrations/steam/steam_vpn_networking_manager.h"
#include <charconv>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
static uint64_t number(std::string_view s) {
  uint64_t n = 0;
  auto [ptr, ec] = std::from_chars(s.data(), s.data()+s.size(), n);
  return ec == std::errc{} && ptr == s.data()+s.size() ? n : 0;
}
static bool validPort(uint64_t p) { return p >= 1024 && p <= 65535 && p != 6969 && p != 8000 && p != 9000; }
static void emit(std::string line) {
  std::replace_if(line.begin(),line.end(),[](char c){return c=='\r' || c=='\n';},' ');
  std::printf("BRT/1 %s\n", line.c_str()); std::fflush(stdout);
}
struct Stop {};
constexpr AppId_t boundaryAppId = 1364020;
static bool validLobby(uint64_t n) {
  CSteamID id(n);
  return id.IsValid() && id.IsLobby() && id.GetEUniverse()==k_EUniversePublic && id.GetAccountID()!=0;
}
static bool isBrtLobby(CSteamID lobby) {
  return std::string_view(SteamMatchmaking()->GetLobbyData(lobby,"brt_protocol"))=="1" &&
         validPort(number(SteamMatchmaking()->GetLobbyData(lobby,"brt_udp")));
}
struct LobbyLookup {
  CSteamID lobby;
  bool complete=false, compatible=false;
  void request(CSteamID id) {
    lobby=id;
    complete=!SteamMatchmaking()->RequestLobbyData(id);
    compatible=false;
  }
  STEAM_CALLBACK(LobbyLookup, onData, LobbyDataUpdate_t);
};
void LobbyLookup::onData(LobbyDataUpdate_t *event) {
  if (event->m_ulSteamIDLobby!=lobby.ConvertToUint64() || event->m_ulSteamIDMember!=event->m_ulSteamIDLobby) return;
  complete=true;
  compatible=event->m_bSuccess && isBrtLobby(lobby);
}
struct Invitations {
  LobbyLookup lookup;
  CSteamID invitedBy;
  Clock::time_point deadline;
  void poll() {
    if (!lookup.lobby.IsValid()) return;
    if (Clock::now()<deadline && !lookup.complete) return;
    if (Clock::now()<deadline && lookup.compatible)
      emit("join-request "+std::to_string(lookup.lobby.ConvertToUint64())+" "+std::to_string(invitedBy.ConvertToUint64()));
    lookup.lobby.Clear();
  }
  STEAM_CALLBACK(Invitations, onJoin, GameLobbyJoinRequested_t);
};
void Invitations::onJoin(GameLobbyJoinRequested_t *event) {
  if (!validLobby(event->m_steamIDLobby.ConvertToUint64())) return;
  invitedBy=event->m_steamIDFriend;
  deadline=Clock::now()+10s;
  lookup.request(event->m_steamIDLobby);
}
static void invite(std::string_view command, CSteamID lobby) {
  if (!validLobby(lobby.ConvertToUint64()) || SteamMatchmaking()->GetLobbyOwner(lobby)!=SteamUser()->GetSteamID()) {
    emit("invite no-host"); return;
  }
  if (command=="invite") {
    SteamFriends()->ActivateGameOverlayInviteDialog(lobby);
    emit(SteamUtils()->IsOverlayEnabled()?"invite overlay-requested":"invite overlay-unavailable");
    // Encode UTF-8 bytes so a persona name cannot inject stdout protocol records.
    std::string list="friends";
    constexpr char hex[]="0123456789abcdef";
    for(int i=0;i<SteamFriends()->GetFriendCount(k_EFriendFlagImmediate);++i) {
      auto id=SteamFriends()->GetFriendByIndex(i,k_EFriendFlagImmediate);
      if(!id.IsValid()) continue;
      list+=" "+std::to_string(id.ConvertToUint64())+":";
      for(unsigned char c: std::string_view(SteamFriends()->GetFriendPersonaName(id))) {
        list+=hex[c>>4]; list+=hex[c&15];
      }
    }
    emit(list);
  } else {
    CSteamID target(number(command.substr(7)));
    if (!target.IsValid() || !SteamFriends()->HasFriend(target,k_EFriendFlagImmediate)) emit("invite not-friend");
    else emit(SteamMatchmaking()->InviteUserToLobby(lobby,target)?"invite sent":"invite failed");
  }
}
static bool input(CSteamID hostLobby={}) {
  HANDLE pipe = GetStdHandle(STD_INPUT_HANDLE);
  DWORD n = 0;
  if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &n, nullptr)) throw Stop{};
  static std::string pending;
  bool status = false;
  while (n--) {
    char c; DWORD got;
    if (!ReadFile(pipe, &c, 1, &got, nullptr) || !got) throw Stop{};
    if (c == '\r') continue;
    if (c == '\n') {
      if (pending == "leave") throw Stop{};
      if (pending == "status") status = true;
      if (pending == "invite" || pending.starts_with("invite ")) invite(pending,hostLobby);
      pending.clear();
    } else if (pending.size() < 32) pending += c; else throw Stop{};
  }
  return status;
}
template<class T> T result(SteamAPICall_t call) {
  const auto until = Clock::now()+25s;
  bool fail = false;
  while (call && !SteamUtils()->IsAPICallCompleted(call, &fail)) {
    input(); SteamAPI_RunCallbacks();
    if (Clock::now()>until) throw std::runtime_error("Lobby request timed out");
    std::this_thread::sleep_for(20ms);
  }
  T response{};
  if (!call || fail || !SteamUtils()->GetAPICallResult(call, &response, sizeof(T), T::k_iCallback, &fail) || fail)
    throw std::runtime_error("Steam Lobby request failed");
  return response;
}
static void checkSubnet() {
  PMIB_IPFORWARD_TABLE2 routes = nullptr;
  if (GetIpForwardTable2(AF_INET,&routes) != NO_ERROR) throw std::runtime_error("Cannot inspect IPv4 routes");
  bool clash = false;
  for (ULONG i=0;i<routes->NumEntries;++i) {
    auto p = routes->Table[i].DestinationPrefix;
    if (!p.PrefixLength) continue;
    const auto bits = (std::min)(24u, static_cast<unsigned>(p.PrefixLength));
    const uint32_t mask = 0xffffffffu << (32-bits);
    if ((ntohl(p.Prefix.Ipv4.sin_addr.s_addr) & mask) == (0x0afcfe00u & mask)) clash=true;
  }
  FreeMibTable(routes);
  if (clash) throw std::runtime_error("Route overlaps 10.252.254.0/24; disconnect conflicting VPN first");
}
struct Lobby { CSteamID id; ~Lobby() { if(id.IsValid()) SteamMatchmaking()->LeaveLobby(id); } };
static void run(bool host, uint64_t arg, Invitations &events) {
  if (!SteamUser()->BLoggedOn()) throw std::runtime_error("Steam account is offline");
  auto mm = SteamMatchmaking();
  Lobby lobby;
  if (host) {
    auto r = result<LobbyCreated_t>(mm->CreateLobby(k_ELobbyTypeFriendsOnly,16));
    if (r.m_eResult != k_EResultOK) throw std::runtime_error("Lobby creation rejected");
    lobby.id = CSteamID(r.m_ulSteamIDLobby);
    if (!mm->SetLobbyData(lobby.id,"brt_protocol","1") ||
        !mm->SetLobbyData(lobby.id,"brt_udp",std::to_string(arg).c_str())) throw std::runtime_error("Could not publish game port");
  } else {
    LobbyLookup lookup;
    lookup.request(CSteamID(arg));
    const auto until=Clock::now()+10s;
    while (!lookup.complete && Clock::now()<until) {
      input(); SteamAPI_RunCallbacks(); std::this_thread::sleep_for(20ms);
    }
    if (!lookup.compatible) throw std::runtime_error("Not a compatible BRT lobby or lobby data unavailable");
    auto r = result<LobbyEnter_t>(mm->JoinLobby(CSteamID(arg)));
    if (r.m_EChatRoomEnterResponse != k_EChatRoomEnterResponseSuccess || r.m_ulSteamIDLobby != arg)
      throw std::runtime_error("Lobby rejected; check ID and Steam friendship");
    lobby.id = CSteamID(arg);
  }
  const auto me = SteamUser()->GetSteamID(), owner = mm->GetLobbyOwner(lobby.id);
  auto port = number(mm->GetLobbyData(lobby.id,"brt_udp"));
  if (!owner.IsValid() || (owner==me)!=host || !validPort(port) || std::string_view(mm->GetLobbyData(lobby.id,"brt_protocol"))!="1" ||
      (!host && !SteamFriends()->HasFriend(owner,k_EFriendFlagImmediate)))
    throw std::runtime_error("Not a compatible BRT friend lobby");
  checkSubnet();
  SteamVpnNetworkingManager net;
  SteamVpnBridge bridge(&net);
  if (!net.initialize()) throw std::runtime_error("Steam networking unavailable");
  net.setHostSteamID(owner); net.setVpnBridge(&bridge);
  if (!bridge.start({.deviceName="BRT-Steam", .virtualSubnet="10.252.254.0", .subnetMask="255.255.255.0", .gamePort=static_cast<uint16_t>(port), .hosting=host}))
    throw std::runtime_error(bridge.takeFailure().value_or("TUN start failed; check elevation and Wintun"));
  struct Cleanup { SteamVpnNetworkingManager &n; SteamVpnBridge &b;
    ~Cleanup(){ n.stopMessageHandler(); b.stop(); n.setVpnBridge(nullptr); n.clearPeers(); }
  } cleanup{net,bridge};
  net.startMessageHandler();
  std::string last;
  const auto until=Clock::now()+45s;
  for (;;) {
    bool query=input(host?lobby.id:CSteamID{});
    SteamAPI_RunCallbacks();
    events.poll();
    if (!SteamUser()->BLoggedOn() || owner!=mm->GetLobbyOwner(lobby.id)) throw std::runtime_error("Steam disconnected or owner left");
    if (auto failure=bridge.takeFailure()) throw std::runtime_error(*failure);
    std::set<CSteamID> allowed;
    bool member=false;
    for (int i=0;i<mm->GetNumLobbyMembers(lobby.id);++i) {
      auto id=mm->GetLobbyMemberByIndex(lobby.id,i);
      if (id==me) member=true;
      else if ((host || id==owner) && SteamFriends()->HasFriend(id,k_EFriendFlagImmediate)) allowed.insert(id);
    }
    if (!member) throw std::runtime_error("No longer a Lobby member");
    net.syncPeers(allowed);
    std::string local=bridge.getLocalIP(), remote=host?local:"";
    if (!host) for(auto &[ip,r]:bridge.getRoutingTable()) if(!r.isLocal && r.peerId.value()==owner.ConvertToUint64() && allowed.contains(owner)) remote=bridge.ipToString(ip);
    if (!local.empty() && !remote.empty()) {
      std::string state="ready "+std::to_string(lobby.id.ConvertToUint64())+" "+local+" "+remote+" "+std::to_string(port);
      if (!last.empty() && state!=last) throw std::runtime_error("TUN endpoint changed; rejoin");
      if (state!=last || query) emit(state);
      last=state;
    } else if (!last.empty() || Clock::now()>until) throw std::runtime_error("Host TUN route lost or timed out");
    else if(query) emit("waiting");
    std::this_thread::sleep_for(50ms);
  }
}
int main(int argc,char **argv) {
  std::cout.rdbuf(std::cerr.rdbuf());
  std::wcout.rdbuf(std::wcerr.rdbuf());
  if(argc==2 && std::string_view(argv[1])=="--version"){emit("version " BRT_RELEASE_VERSION);return 0;}
  if(argc==2 && std::string_view(argv[1])=="--probe-stdio"){
    emit("version 1");
    try { for (;;) { if(input()) emit("idle"); std::this_thread::sleep_for(20ms); } }
    catch(const Stop &) { emit("closed"); return 0; }
  }
  bool host=argc==3 && std::string_view(argv[1])=="create";
  uint64_t arg=argc==3?number(argv[2]):0;
  bool listen=argc==2 && std::string_view(argv[1])=="listen";
  if (!listen && (argc!=3 || (host?!validPort(arg):((std::string_view(argv[1])!="join" && std::string_view(argv[1])!="+connect_lobby") || !validLobby(arg))))) {
    emit("error Usage: listen | create PORT | join LOBBY_ID | +connect_lobby LOBBY_ID | --version");return 2;
  }
  SteamErrMsg initError{};
  if(SteamAPI_InitEx(&initError)!=k_ESteamAPIInitResult_OK){
    emit(std::string("error boundary-init ")+initError);return 1;
  }
  int rc=0;
  try {
    Invitations events;
    if (SteamUtils()->GetAppID()!=boundaryAppId) throw std::runtime_error("boundary-appid");
    if (!SteamApps()->BIsSubscribedApp(boundaryAppId)) throw std::runtime_error("boundary-license");
    if(listen) {
      emit("listening "+std::to_string(SteamUtils()->GetAppID()));
      for (;;) { if(input()) emit("idle"); SteamAPI_RunCallbacks(); events.poll(); std::this_thread::sleep_for(50ms); }
    } else run(host,arg,events);
  } catch(const Stop &) {} catch(const std::exception &e){emit(std::string("error ")+e.what());rc=1;}
  SteamAPI_Shutdown();return rc;
}
