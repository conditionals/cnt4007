#ifndef PEER_CONNECTION_H
#define PEER_CONNECTION_H

#include "protocol.h"
#include "stream_decoder.h"
#include <functional>
#include <string>
#include <mutex>
#include <optional>
#include <thread>
#include <atomic>
#include <cstdint>

// Forward declaration
class FileManager;

class PeerConnection {
public:
    using MessageHandler = std::function<void(uint32_t, const protocol::Message&)>;

    // Constructor for an outgoing connection (Client)
    PeerConnection(int socketFd, uint32_t remotePeerId, uint32_t myPeerId, FileManager& fileMgr,
                   MessageHandler handler = {});

    // Constructor for an incoming connection (Server)
    // remotePeerId is unknown until handshake is received
    PeerConnection(int socketFd, uint32_t myPeerId, FileManager& fileMgr,
                   MessageHandler handler = {});

    ~PeerConnection();

    // Starts the background thread to read from the socket
    void startReadLoop();

    // Sends a handshake to the remote peer
    void sendHandshake();

    // Sends a protocol message to the remote peer
    void sendMessage(const protocol::Message& msg);

    void closeConnection();

    uint32_t getRemotePeerId() const { return remotePeerId; }
    bool isNeighborInterested() const { return isConnected && neighborInterested; }

    uint64_t takeDownloadedBytes() { return downloadedBytes.exchange(0); }
    bool finishedExchange() const { return neighborComplete && (completeAnnounced || !isConnected); }

private:
    size_t neighborPieceCount = 0;
    std::atomic<uint64_t> downloadedBytes{0};
    std::atomic<bool> neighborComplete{false};
    std::atomic<bool> completeAnnounced{false};
    int sockfd;
    uint32_t myPeerId;
    std::atomic<uint32_t> remotePeerId;
    FileManager& fileManager;
    MessageHandler messageHandler;
    std::mutex sendMutex;
    bool handshakeSent = false;
    bool bitfieldSent = false;
    size_t announcedDownloads = 0;
    bool uploadChoked = true; // Protected by sendMutex, along with outgoing frames.
    std::atomic<bool> neighborInterested{false};
    // Only the read thread updates this neighbor's download state.
    std::vector<bool> neighborPieces;
    bool choked = true;
    std::optional<bool> lastInterestSent;
    std::optional<uint32_t> pendingPiece;

    protocol::StreamDecoder decoder;
    std::thread readThread;
    std::atomic<bool> isConnected;

    // The main loop that reads bytes from TCP and feeds them to the StreamDecoder
    void receiveLoop();
    void finishHandshake();
    void announceDownloads();

    // Processes a fully decoded message
    void handleMessage(const protocol::Message& msg);
    void requestNextPiece();
    void updateInterest();
};

int connectToPeer(const std::string& hostname, int port);

#endif
