// Minetest
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "network/connection.h"
#include "network/networkexceptions.h"
#include "network/networkpacket.h"
#include "network/peerhandler.h"
#include "constants.h" // PEER_ID_SERVER
#include "log.h"
#include "util/pointer.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>

// VoxHack: the client and the server it plays on are always in the same
// process, so they talk through memory - each message handed over whole and
// in order, as the network protocol would have it - not over a network: no
// sockets, no ports, no resending, nothing split up. The messages themselves
// are unchanged (demos record them: client/nhv_demo.h).

namespace con
{

namespace
{

// the one client's peer id on the server (the server's own is PEER_ID_SERVER)
constexpr session_t LOCAL_CLIENT_ID = PEER_ID_SERVER + 1;

enum class LocalEventType { Added, Removed, Data };

struct LocalEvent {
	LocalEventType type = LocalEventType::Data;
	session_t peer_id = 0;
	bool timeout = false;
	Buffer<u8> data;

	LocalEvent() = default;
	LocalEvent(LocalEventType type, session_t peer_id) : type(type), peer_id(peer_id) {}
};

// what the two ends share: one queue each way (0: to the server, 1: to the
// client), and whether a client is on
struct LocalLink {
	std::mutex mutex;
	std::condition_variable arrived[2];
	std::deque<LocalEvent> queue[2];
	bool client_on = false;

	void put(int to, LocalEvent &&e)
	{
		queue[to].push_back(std::move(e));
		arrived[to].notify_one();
	}
};

// the server's link, for a client to join (one server at a time)
std::mutex g_server_mutex;
std::weak_ptr<LocalLink> g_server_link;

const Address &localAddress()
{
	static const Address addr(127, 0, 0, 1, 0);
	return addr;
}

class LocalPeer final : public IPeer {
public:
	LocalPeer(session_t id) : IPeer(id) {}
	const Address &getAddress() const override { return localAddress(); }
};

class LocalConnection final : public IConnection
{
public:
	LocalConnection(bool is_server, PeerHandler *handler) :
		m_is_server(is_server), m_handler(handler)
	{
		if (is_server) {
			m_link = std::make_shared<LocalLink>();
			std::lock_guard<std::mutex> lock(g_server_mutex);
			g_server_link = m_link;
		}
	}

	~LocalConnection() override
	{
		if (m_is_server) {
			// (the client told the server's gone)
			if (m_link) {
				std::lock_guard<std::mutex> lock(m_link->mutex);
				if (m_link->client_on) {
					m_link->client_on = false;
					m_link->put(1, {LocalEventType::Removed, PEER_ID_SERVER});
				}
			}
			std::lock_guard<std::mutex> lock(g_server_mutex);
			if (g_server_link.lock() == m_link)
				g_server_link.reset();
		} else {
			Disconnect();
		}
	}

	void Connect(Address address) override
	{
		if (m_is_server)
			return;
		{
			std::lock_guard<std::mutex> lock(g_server_mutex);
			m_link = g_server_link.lock();
		}
		if (!m_link) {
			errorstream << "Local connection: no server to join" << std::endl;
			return;
		}
		std::lock_guard<std::mutex> lock(m_link->mutex);
		if (m_link->client_on) {
			errorstream << "Local connection: the server already has its client" << std::endl;
			m_link.reset();
			return;
		}
		m_link->client_on = true;
		m_link->put(0, {LocalEventType::Added, LOCAL_CLIENT_ID});
		m_link->put(1, {LocalEventType::Added, PEER_ID_SERVER});
	}

	bool Connected() override
	{
		if (!m_link)
			return false;
		std::lock_guard<std::mutex> lock(m_link->mutex);
		return m_link->client_on;
	}

	void Disconnect() override
	{
		if (m_is_server || !m_link)
			return;
		std::lock_guard<std::mutex> lock(m_link->mutex);
		if (m_link->client_on) {
			m_link->client_on = false;
			m_link->put(0, {LocalEventType::Removed, LOCAL_CLIENT_ID});
		}
	}

	void DisconnectPeer(session_t peer_id) override
	{
		if (!m_is_server || peer_id != LOCAL_CLIENT_ID || !m_link)
			return;
		std::lock_guard<std::mutex> lock(m_link->mutex);
		if (m_link->client_on) {
			// (both ends hear of it: the server lets its client go as it would
			// one that left, after what was sent to it)
			m_link->client_on = false;
			m_link->put(1, {LocalEventType::Removed, PEER_ID_SERVER});
			m_link->put(0, {LocalEventType::Removed, LOCAL_CLIENT_ID});
		}
	}

	bool ReceiveTimeoutMs(NetworkPacket *pkt, u32 timeout_ms) override
	{
		if (!m_link)
			return false;
		const int mine = m_is_server ? 0 : 1;
		const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
		for (;;) {
			LocalEvent e;
			{
				std::unique_lock<std::mutex> lock(m_link->mutex);
				auto &q = m_link->queue[mine];
				if (q.empty() && timeout_ms > 0)
					m_link->arrived[mine].wait_until(lock, until, [&] { return !q.empty(); });
				if (q.empty())
					return false;
				e = std::move(q.front());
				q.pop_front();
			}
			// (the handler is called with no lock held, as from MTP's Receive)
			switch (e.type) {
			case LocalEventType::Data:
				if (e.data.getSize() < 2) // (shorter than its command)
					continue;
				pkt->putRawPacket(*e.data, e.data.getSize(), e.peer_id);
				return true;
			case LocalEventType::Added: {
				LocalPeer peer(e.peer_id);
				if (m_handler)
					m_handler->peerAdded(&peer);
				continue;
			}
			case LocalEventType::Removed: {
				LocalPeer peer(e.peer_id);
				if (m_handler)
					m_handler->deletingPeer(&peer, e.timeout);
				continue;
			}
			}
		}
	}

	void Send(session_t peer_id, u8 channelnum, NetworkPacket *pkt, bool reliable) override
	{
		if (!m_link)
			return;
		if (m_is_server ? peer_id != LOCAL_CLIENT_ID : peer_id != PEER_ID_SERVER)
			return;
		Buffer<u8> data = pkt->oldForgePacket(); // (a copy: the caller may reuse pkt)
		std::lock_guard<std::mutex> lock(m_link->mutex);
		if (!m_link->client_on)
			return;
		LocalEvent e(LocalEventType::Data, m_is_server ? PEER_ID_SERVER : LOCAL_CLIENT_ID);
		e.data = std::move(data);
		m_link->put(m_is_server ? 1 : 0, std::move(e));
	}

	session_t GetPeerID() const override
	{
		return m_is_server ? PEER_ID_SERVER : LOCAL_CLIENT_ID;
	}

	Address GetPeerAddress(session_t peer_id) override
	{
		if (!knows(peer_id))
			throw PeerNotFoundException("No address for peer found!");
		return localAddress();
	}

	float getPeerStat(session_t peer_id, rtt_stat_type type) override
	{
		return knows(peer_id) ? 0.0f : -1.0f;
	}

	float getLocalStat(rate_stat_type type) override
	{
		return 0.0f;
	}

private:
	bool knows(session_t peer_id)
	{
		if (!m_link || peer_id != (m_is_server ? LOCAL_CLIENT_ID : PEER_ID_SERVER))
			return false;
		std::lock_guard<std::mutex> lock(m_link->mutex);
		return m_link->client_on;
	}

	const bool m_is_server;
	PeerHandler *const m_handler;
	std::shared_ptr<LocalLink> m_link;
};

} // namespace

IConnection *createLocal(bool is_server, PeerHandler *handler)
{
	return new LocalConnection(is_server, handler);
}

}
