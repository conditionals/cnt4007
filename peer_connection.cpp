#include "peer_connection.h"
#include "file_manager.h"
#include <iostream>
#include <algorithm>
#include <unistd.h>
#include <sys/socket.h>
#include <cerrno>
#include <poll.h>
#include <netdb.h>
#include <utility>
#include <stdexcept>

// Helper to establish outgoing TCP connection
int connectToPeer(const std::string& hostname, int port) {
    struct addrinfo hints{}, *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    std::string portStr = std::to_string(port);
    if (getaddrinfo(hostname.c_str(), portStr.c_str(), &hints, &res) != 0) {
        throw std::runtime_error("Failed to resolve hostname: " + hostname);
    }

    int sockfd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sockfd < 0) {
        freeaddrinfo(res);
        throw std::runtime_error("Failed to create socket");
    }

    if (connect(sockfd, res->ai_addr, res->ai_addrlen) < 0) {
        close(sockfd);
        freeaddrinfo(res);
        throw std::runtime_error("Failed to connect to " + hostname + ":" + std::to_string(port));
    }

    freeaddrinfo(res);
    return sockfd;
}

// Helper to send all bytes (handles partial sends)
void sendAll(int sockfd, const protocol::Bytes& data) {
    size_t totalSent = 0;
    while (totalSent < data.size()) {
        ssize_t sent = send(sockfd, data.data() + totalSent, data.size() - totalSent, MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) {
            throw std::runtime_error("Failed to send data to socket.");
        }
        totalSent += sent;
    }
}

PeerConnection::PeerConnection(int socketFd, uint32_t remotePeerId, uint32_t myPeerId, FileManager& fileMgr,
                               MessageHandler handler)
    : sockfd(socketFd), myPeerId(myPeerId), remotePeerId(remotePeerId),
      fileManager(fileMgr), messageHandler(std::move(handler)), neighborPieces(fileMgr.getTotalPieces(), false),
      decoder(1024 * 1024), isConnected(true) {} // 1MB max msg size

PeerConnection::PeerConnection(int socketFd, uint32_t myPeerId, FileManager& fileMgr,
                               MessageHandler handler)
    : PeerConnection(socketFd, 0, myPeerId, fileMgr, std::move(handler)) {}

PeerConnection::~PeerConnection() {
    closeConnection();
}

void PeerConnection::sendHandshake() {
    protocol::Bytes handshake = protocol::encodeHandshake(myPeerId);
    std::lock_guard<std::mutex> lock(sendMutex);
    if (!isConnected) throw std::runtime_error("Connection is closed.");
    if (handshakeSent) return;
    sendAll(sockfd, handshake);
    handshakeSent = true;
    std::cout << "[Network] Peer " << myPeerId << " sent handshake to Peer " << remotePeerId << std::endl;
}

void PeerConnection::sendMessage(const protocol::Message& msg) {
    protocol::Bytes encoded = protocol::encodeMessage(msg);
    std::lock_guard<std::mutex> lock(sendMutex);
    if (!isConnected) throw std::runtime_error("Connection is closed.");
    if (!bitfieldSent) throw std::logic_error("Handshake is still in progress.");
    // A choke can be sent while the requested piece is being read from disk.
    if (msg.type == protocol::MessageType::Piece && uploadChoked) return;
    sendAll(sockfd, encoded);
    if (msg.type == protocol::MessageType::Unchoke) uploadChoked = false;
    if (msg.type == protocol::MessageType::Choke) uploadChoked = true;
}

void PeerConnection::startReadLoop() {
    sendHandshake();
    // Launch a dedicated thread for this peer to handle incoming TCP data
    readThread = std::thread(&PeerConnection::receiveLoop, this);
}

void PeerConnection::finishHandshake() {
    auto id = decoder.getPeerId();
    bool incoming = remotePeerId == 0;
    if (!incoming && id != remotePeerId) throw std::runtime_error("Unexpected peer ID in handshake.");
    remotePeerId = id;
    {
        std::lock_guard<std::mutex> lock(sendMutex);
        // Take the bitfield and its position in the download list in one snapshot.
        bool complete = fileManager.hasCompleteFile();
        auto bits = fileManager.getLocalBitfieldBytes(&announcedDownloads);
        sendAll(sockfd, protocol::encodeMessage({protocol::MessageType::Bitfield, bits}));
        bitfieldSent = true;
        completeAnnounced = complete || announcedDownloads == fileManager.getTotalPieces();
    }
    std::string event = incoming ? "is connected from Peer " : "makes a connection to Peer ";
    fileManager.logEvent(event + std::to_string(id) + ".");
}

void PeerConnection::announceDownloads() {
    for (auto piece : fileManager.downloadsSince(announcedDownloads)) {
        sendMessage(protocol::makeIndexMessage(protocol::MessageType::Have, piece));
        ++announcedDownloads;
        if (announcedDownloads == fileManager.getTotalPieces()) completeAnnounced = true;
    }
}

void PeerConnection::receiveLoop() {
    protocol::Bytes buffer(4096);
    try {
        while (isConnected) {
            // Another connection can finish or release a piece while this socket is idle.
            bool recheck = lastInterestSent.value_or(false);
            pollfd descriptor{sockfd, POLLIN, 0};
            int ready = poll(&descriptor, 1, bitfieldSent ? 500 : -1);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0) throw std::runtime_error("Socket poll failed.");
            if (ready > 0) {
                ssize_t count = recv(sockfd, buffer.data(), buffer.size(), 0);
                if (count < 0 && errno == EINTR) continue;
                if (count < 0) throw std::runtime_error("Socket read failed.");
                if (count == 0) break;
                // Process small batches so short messages don't fill the decoder queue.
                for (ssize_t offset = 0; offset < count; offset += 256) {
                    auto end = std::min(offset + 256, count);
                    decoder.append({buffer.begin() + offset, buffer.begin() + end});
                    if (decoder.hasHandshake() && !bitfieldSent) finishHandshake();

                    while (decoder.hasMessage()) {
                        auto msg = decoder.popMessage();
                        handleMessage(msg);
                        if (messageHandler) messageHandler(remotePeerId, msg);
                    }
                }
            }
            if (bitfieldSent) announceDownloads();
            if (recheck) updateInterest();
            requestNextPiece();
        }
    } catch (const std::exception& e) {
        if (isConnected) std::cerr << "[Network] " << e.what() << std::endl;
    }
    if (pendingPiece) fileManager.releaseRequest(remotePeerId);
    isConnected = false;
    shutdown(sockfd, SHUT_RDWR);
}

void PeerConnection::requestNextPiece() {
    if (choked || pendingPiece || !lastInterestSent.value_or(false)) return;
    pendingPiece = fileManager.reservePiece(remotePeerId, neighborPieces);
    if (pendingPiece) {
        sendMessage(protocol::makeIndexMessage(protocol::MessageType::Request, *pendingPiece));
    }
}

void PeerConnection::updateInterest() {
    bool interested = fileManager.needsAnyPiece(neighborPieces);
    if (lastInterestSent == interested) return;
    auto type = interested ? protocol::MessageType::Interested : protocol::MessageType::NotInterested;
    sendMessage({type, {}});
    lastInterestSent = interested;
}

void PeerConnection::handleMessage(const protocol::Message& msg) {
    using protocol::MessageType;
    switch (msg.type) {
    case MessageType::Bitfield:
        neighborPieces = protocol::unpackBitfield(msg.payload, fileManager.getTotalPieces());
        neighborPieceCount = std::count(neighborPieces.begin(), neighborPieces.end(), true);
        neighborComplete = neighborPieceCount == neighborPieces.size();
        updateInterest();
        break;
    case MessageType::Have: {
        auto index = protocol::getPieceIndex(msg);
        if (!neighborPieces.at(index)) {
            neighborPieces[index] = true;
            ++neighborPieceCount;
            neighborComplete = neighborPieceCount == neighborPieces.size();
        }
        fileManager.logEvent("received the 'have' message from " + std::to_string(remotePeerId) +
                             " for the piece " + std::to_string(protocol::getPieceIndex(msg)) + ".");
        updateInterest();
        break;
    }
    case MessageType::Unchoke:
        choked = false;
        fileManager.logEvent("is unchoked by " + std::to_string(remotePeerId) + ".");
        break;
    case MessageType::Choke:
        choked = true;
        fileManager.logEvent("is choked by " + std::to_string(remotePeerId) + ".");
        if (pendingPiece) fileManager.releaseRequest(remotePeerId);
        pendingPiece.reset();
        break;
    case MessageType::Piece: {
        auto index = protocol::getPieceIndex(msg);
        if (pendingPiece != index) break; // A reply can arrive after a choke.
        if (fileManager.savePiece(index, {msg.payload.begin() + 4, msg.payload.end()}, remotePeerId.load())) {
            downloadedBytes += msg.payload.size() - 4;
        }
        pendingPiece.reset();
        break;
    }
    case MessageType::Interested:
    case MessageType::NotInterested: {
        neighborInterested = msg.type == MessageType::Interested;
        std::string name = neighborInterested ? "interested" : "not interested";
        fileManager.logEvent("received the '" + name + "' message from " + std::to_string(remotePeerId) + ".");
        break;
    }
    case MessageType::Request: {
        {
            std::lock_guard<std::mutex> lock(sendMutex);
            if (uploadChoked) break;
        }
        auto index = protocol::getPieceIndex(msg);
        protocol::Bytes data;
        try {
            data = fileManager.getPieceData(index);
        } catch (const std::invalid_argument&) {
            break; // We don't have this piece.
        }
        sendMessage(protocol::makePieceMessage(index, data));
        break;
    }
    }
}

void PeerConnection::closeConnection() {
    if (sockfd < 0) return;
    isConnected = false;
    shutdown(sockfd, SHUT_RDWR);
    if (readThread.joinable()) readThread.join();
    std::lock_guard<std::mutex> lock(sendMutex);
    close(sockfd);
    sockfd = -1;
}
