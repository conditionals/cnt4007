#include "file_manager.h"
#include "peer_connection.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace protocol;

static void writeFrame(int fd, const Bytes& bytes) {
    assert(send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(bytes.size()));
}

static void expectBytes(int fd, const Bytes& expected) {
    Bytes received(expected.size());
    assert(recv(fd, received.data(), received.size(), MSG_WAITALL) == static_cast<ssize_t>(received.size()));
    assert(received == expected);
}

// The interest update and the announcement can be produced on different poll cycles.
static void expectDownload(int fd, uint32_t piece) {
    auto have = encodeMessage(makeIndexMessage(MessageType::Have, piece));
    auto done = encodeMessage({MessageType::NotInterested, {}});
    Bytes received(have.size() + done.size());
    assert(recv(fd, received.data(), received.size(), MSG_WAITALL) == static_cast<ssize_t>(received.size()));
    Bytes haveFirst = have;
    haveFirst.insert(haveFirst.end(), done.begin(), done.end());
    done.insert(done.end(), have.begin(), have.end());
    assert(received == haveFirst || received == done);
}

static void expectRequest(int fd, uint32_t index) {
    Bytes frame(9);
    assert(recv(fd, frame.data(), frame.size(), MSG_WAITALL) == 9);
    auto message = decodeMessage(frame);
    assert(message.type == MessageType::Request && getPieceIndex(message) == index);
}

static void expectControl(int fd, MessageType type) {
    Bytes frame(5);
    assert(recv(fd, frame.data(), frame.size(), MSG_WAITALL) == 5);
    assert(decodeMessage(frame).type == type);
}

int main() {
    namespace fs = std::filesystem;
    auto cwd = fs::current_path();
    char dir[] = "/tmp/cnt4007-connections-XXXXXX";
    if (!mkdtemp(dir)) return 1;
    fs::current_path(dir);
    FileManager files(1001, CommonConfig{2, 5, 15, "test.dat", 3, 2, 2}, false);

    int a[2], b[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, a) == 0);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, b) == 0);
    timeval timeout{3, 0};
    for (int reader : {a[1], b[1]}) {
        assert(setsockopt(reader, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    }
    PeerConnection first(a[0], 1002, 1001, files);
    PeerConnection second(b[0], 1001, files);
    first.startReadLoop();
    second.startReadLoop();
    expectBytes(a[1], encodeHandshake(1001));
    writeFrame(a[1], encodeHandshake(1002));
    expectBytes(a[1], encodeMessage({MessageType::Bitfield, {0}}));
    writeFrame(a[1], encodeMessage({MessageType::Bitfield, {0x40}}));
    expectControl(a[1], MessageType::Interested);
    writeFrame(a[1], encodeMessage(makeIndexMessage(MessageType::Have, 1)));
    writeFrame(a[1], encodeMessage({MessageType::Unchoke, {}}));
    expectRequest(a[1], 1);
    expectBytes(b[1], encodeHandshake(1001));
    writeFrame(b[1], encodeHandshake(1003));
    expectBytes(b[1], encodeMessage({MessageType::Bitfield, {0}}));
    writeFrame(b[1], encodeMessage({MessageType::Bitfield, {0}}));
    expectControl(b[1], MessageType::NotInterested);
    writeFrame(b[1], encodeMessage(makeIndexMessage(MessageType::Have, 1)));
    expectControl(b[1], MessageType::Interested);
    writeFrame(b[1], encodeMessage({MessageType::Unchoke, {}}));
    pollfd other{b[1], POLLIN, 0};
    assert(poll(&other, 1, 100) == 0);

    writeFrame(a[1], encodeMessage({MessageType::Choke, {}}));
    expectRequest(b[1], 1);
    writeFrame(b[1], encodeMessage(makePieceMessage(1, {33})));
    expectDownload(b[1], 1);
    expectDownload(a[1], 1);
    writeFrame(b[1], encodeMessage(makeIndexMessage(MessageType::Have, 0)));
    expectControl(b[1], MessageType::Interested);
    expectRequest(b[1], 0);
    // A asks for the piece we just got from B. Uploads start choked.
    auto request = encodeMessage(makeIndexMessage(MessageType::Request, 1));
    writeFrame(a[1], encodeMessage({MessageType::Interested, {}}));
    writeFrame(a[1], request);
    writeFrame(a[1], encodeMessage(makeIndexMessage(MessageType::Have, 0)));
    expectControl(a[1], MessageType::Interested);
    assert(first.isNeighborInterested());

    first.sendMessage({MessageType::Unchoke, {}});
    expectControl(a[1], MessageType::Unchoke);
    writeFrame(a[1], encodeMessage(makeIndexMessage(MessageType::Request, 0))); // missing locally
    writeFrame(a[1], request);
    expectBytes(a[1], encodeMessage(makePieceMessage(1, {33})));

    first.sendMessage({MessageType::Choke, {}});
    expectControl(a[1], MessageType::Choke);
    writeFrame(a[1], request);
    writeFrame(a[1], encodeMessage({MessageType::NotInterested, {}}));
    // Closing B frees the last piece for A.
    close(b[1]);
    writeFrame(a[1], encodeMessage({MessageType::Unchoke, {}}));
    expectRequest(a[1], 0);
    assert(!first.isNeighborInterested());
    writeFrame(a[1], encodeMessage(makePieceMessage(0, {11, 22})));
    expectDownload(a[1], 0);
    shutdown(a[1], SHUT_WR);
    char byte;
    assert(recv(a[1], &byte, 1, 0) == 0);
    close(a[1]);
    first.closeConnection();
    second.closeConnection();
    assert(files.hasCompleteFile());
    std::ifstream file("peer_1001/test.dat", std::ios::binary);
    Bytes saved{std::istreambuf_iterator<char>(file), {}};
    assert(saved == Bytes({11, 22, 33}));
    std::ifstream log("log_peer_1001.log");
    std::string history{std::istreambuf_iterator<char>(log), {}};
    for (const char* event : {"makes a connection to Peer 1002.", "is connected from Peer 1003.",
                              "is choked by 1002.", "is unchoked by 1003.",
                              "received the 'have' message from 1003 for the piece 1.",
                              "received the 'interested' message from 1002.",
                              "received the 'not interested' message from 1002.",
                              "has downloaded the piece 1 from 1003. Now the number of pieces it has is 1.",
                              "has downloaded the piece 0 from 1002. Now the number of pieces it has is 2.",
                              "has downloaded the complete file."}) {
        assert(history.find(std::string(": Peer 1001 ") + event) != std::string::npos);
    }
    fs::current_path(cwd);
    fs::remove_all(dir);
}
