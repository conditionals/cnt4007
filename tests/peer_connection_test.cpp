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

static void expectRequest(int fd, uint32_t index) {
    Bytes frame(9);
    assert(recv(fd, frame.data(), frame.size(), MSG_WAITALL) == 9);
    auto message = decodeMessage(frame);
    assert(message.type == MessageType::Request && getPieceIndex(message) == index);
}

static void expectInterest(int fd, MessageType type) {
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
    writeFrame(a[1], encodeHandshake(1002));
    writeFrame(a[1], encodeMessage({MessageType::Bitfield, {0x80}}));
    expectInterest(a[1], MessageType::Interested);
    writeFrame(a[1], encodeMessage(makeIndexMessage(MessageType::Have, 0)));
    writeFrame(a[1], encodeMessage({MessageType::Unchoke, {}}));
    expectRequest(a[1], 0);
    writeFrame(b[1], encodeHandshake(1003));
    writeFrame(b[1], encodeMessage({MessageType::Bitfield, {0}}));
    expectInterest(b[1], MessageType::NotInterested);
    writeFrame(b[1], encodeMessage(makeIndexMessage(MessageType::Have, 0)));
    expectInterest(b[1], MessageType::Interested);
    writeFrame(b[1], encodeMessage({MessageType::Unchoke, {}}));
    pollfd other{b[1], POLLIN, 0};
    assert(poll(&other, 1, 100) == 0);

    writeFrame(a[1], encodeMessage({MessageType::Choke, {}}));
    expectRequest(b[1], 0);
    writeFrame(b[1], encodeMessage(makePieceMessage(0, {11, 22})));
    expectInterest(b[1], MessageType::NotInterested);
    expectInterest(a[1], MessageType::NotInterested);
    writeFrame(b[1], encodeMessage(makeIndexMessage(MessageType::Have, 1)));
    expectInterest(b[1], MessageType::Interested);
    expectRequest(b[1], 1);
    // Closing B frees the last piece for A.
    close(b[1]);
    writeFrame(a[1], encodeMessage(makeIndexMessage(MessageType::Have, 1)));
    expectInterest(a[1], MessageType::Interested);
    writeFrame(a[1], encodeMessage({MessageType::Unchoke, {}}));
    expectRequest(a[1], 1);
    writeFrame(a[1], encodeMessage(makePieceMessage(1, {33})));
    expectInterest(a[1], MessageType::NotInterested);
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
    fs::current_path(cwd);
    fs::remove_all(dir);
}
