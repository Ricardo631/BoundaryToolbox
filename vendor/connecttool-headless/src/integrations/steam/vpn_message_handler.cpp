#include "vpn_message_handler.h"
#include "network/vpn/vpn_protocol.h"
#include "network/protocol/wire_codec.h"
#include "steam_vpn_bridge.h"
#include "steam_vpn_networking_manager.h"
#include <algorithm>
#include <iostream>
#include <isteamnetworkingmessages.h>
#include <steam_api.h>

VpnMessageHandler::VpnMessageHandler(ISteamNetworkingMessages *interface,
                                     SteamVpnNetworkingManager *manager)
    : interface_(interface), manager_(manager), running_(false),
      currentPollInterval_(MIN_POLL_INTERVAL) {}

VpnMessageHandler::~VpnMessageHandler() { stop(); }

void VpnMessageHandler::start() {
  if (running_.exchange(true)) {
    return;
  }
  currentPollInterval_ = MIN_POLL_INTERVAL;
  ioThread_ = std::jthread([this](std::stop_token stopToken) { runInternalLoop(stopToken); });
}

void VpnMessageHandler::stop() {
  if (!running_.exchange(false)) {
    return;
  }

  if (ioThread_.joinable()) {
    ioThread_.request_stop();
    ioThread_.join();
  }

}

void VpnMessageHandler::runInternalLoop(std::stop_token stopToken) {
  while (running_ && !stopToken.stop_requested()) {
    pollMessages();
    std::this_thread::sleep_for(currentPollInterval_);
  }
}

void VpnMessageHandler::pollMessages() {
  if (!interface_) {
    return;
  }
  ISteamNetworkingMessage *incoming[64];
  const int numMsgs = interface_->ReceiveMessagesOnChannel(SteamVpnNetworkingManager::VPN_CHANNEL, incoming, 64);
  for (int i = 0; i < numMsgs; ++i) {
    ISteamNetworkingMessage *msg = incoming[i];
    const uint8_t *data = static_cast<const uint8_t *>(msg->m_pData);
    const size_t size = msg->m_cbSize;
    const CSteamID sender = msg->m_identityPeer.GetSteamID();
    const auto envelope = connecttool::wire::decodeEnvelope(std::as_bytes(std::span{data, size}));
    if (envelope && envelope->type == VpnMessageType::SESSION_HELLO) {
      msg->Release();
      continue;
    }
    if (manager_) {
      manager_->handleIncomingVpnMessage(data, size, sender);
    }
    msg->Release();
  }
  if (numMsgs > 0) {
    currentPollInterval_ = MIN_POLL_INTERVAL;
  } else {
    currentPollInterval_ = std::min(currentPollInterval_ + POLL_INCREMENT, MAX_POLL_INTERVAL);
  }
}
