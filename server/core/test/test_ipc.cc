#include "../internal/ipc.hh"

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>

using maxscale::ipc::Channel;
using maxscale::ipc::Frame;
using maxscale::ipc::FrameDecoder;

namespace
{
class ScopedFd
{
public:
    explicit ScopedFd(int fd = -1)
        : m_fd(fd)
    {
    }

    ~ScopedFd()
    {
        reset();
    }

    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

    int get() const
    {
        return m_fd;
    }

    int release()
    {
        return std::exchange(m_fd, -1);
    }

    void reset(int fd = -1)
    {
        if (m_fd != -1)
        {
            close(m_fd);
        }
        m_fd = fd;
    }

private:
    int m_fd {-1};
};

std::vector<uint8_t> drain_fd(int fd)
{
    std::vector<uint8_t> rval;
    uint8_t buffer[8192];

    while (true)
    {
        auto nread = read(fd, buffer, sizeof(buffer));
        if (nread > 0)
        {
            rval.insert(rval.end(), buffer, buffer + nread);
        }
        else if (nread == 0 || (nread == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)))
        {
            break;
        }
        else
        {
            FAIL("read failed");
        }
    }

    return rval;
}

void write_all(int fd, const std::vector<uint8_t>& bytes, size_t offset = 0)
{
    while (offset < bytes.size())
    {
        auto nwritten = write(fd, bytes.data() + offset, bytes.size() - offset);
        REQUIRE(nwritten > 0);
        offset += nwritten;
    }
}

std::vector<Frame> decode_all(const std::vector<uint8_t>& bytes, uint32_t max_size)
{
    FrameDecoder decoder(max_size);
    std::vector<Frame> frames;
    std::string error;

    REQUIRE(decoder.input(bytes.data(), bytes.size(), &frames, &error));
    CHECK(error.empty());
    return frames;
}
}

SCENARIO("core IPC creates non-blocking close-on-exec socketpairs")
{
    std::string error;
    auto pair = maxscale::ipc::create_socketpair(&error);
    ScopedFd parent(pair.parent);
    ScopedFd child(pair.child);

    REQUIRE(pair.valid());
    CHECK(error.empty());

    for (auto fd : {parent.get(), child.get()})
    {
        REQUIRE(fd != -1);
        CHECK((fcntl(fd, F_GETFL, 0) & O_NONBLOCK) != 0);
        CHECK((fcntl(fd, F_GETFD, 0) & FD_CLOEXEC) != 0);
    }
}

SCENARIO("core IPC frame decoder handles partial and coalesced frames")
{
    auto first = maxscale::ipc::encode_frame(7, 1, 42, "abc");
    auto second = maxscale::ipc::encode_frame(8, 0, 43, "defg");
    first.insert(first.end(), second.begin(), second.end());

    FrameDecoder decoder(128);
    std::vector<Frame> frames;
    std::string error;

    REQUIRE(decoder.input(first.data(), 5, &frames, &error));
    CHECK(frames.empty());
    CHECK(decoder.buffered_bytes() == 5);

    REQUIRE(decoder.input(first.data() + 5, first.size() - 5, &frames, &error));
    REQUIRE(frames.size() == 2);
    CHECK(frames[0].type == 7);
    CHECK(frames[0].flags == 1);
    CHECK(frames[0].request_id == 42);
    CHECK(std::string(frames[0].payload.begin(), frames[0].payload.end()) == "abc");
    CHECK(frames[1].type == 8);
    CHECK(frames[1].request_id == 43);
    CHECK(std::string(frames[1].payload.begin(), frames[1].payload.end()) == "defg");
    CHECK(decoder.buffered_bytes() == 0);
}

SCENARIO("core IPC frame decoder rejects oversized frames")
{
    auto encoded = maxscale::ipc::encode_frame(1, 0, 1, "payload");
    FrameDecoder decoder(maxscale::ipc::FRAME_HEADER_SIZE + 3);
    std::vector<Frame> frames;
    std::string error;

    CHECK_FALSE(decoder.input(encoded.data(), encoded.size(), &frames, &error));
    CHECK(frames.empty());
    CHECK(error == "IPC frame exceeds the configured maximum size");
    CHECK(decoder.buffered_bytes() == 0);
}

SCENARIO("core IPC channel registers and unregisters on a worker")
{
    auto pair = maxscale::ipc::create_socketpair();
    REQUIRE(pair.valid());

    ScopedFd peer(pair.child);
    mxb::Worker worker;
    Channel channel(pair.parent, {});

    REQUIRE(channel.add_to_worker(&worker));
    CHECK(channel.remove_from_worker());
    CHECK_FALSE(channel.closed());
}

SCENARIO("core IPC channel reads multiple frames and reports peer close")
{
    auto pair = maxscale::ipc::create_socketpair();
    REQUIRE(pair.valid());

    ScopedFd peer(pair.child);
    std::vector<Frame> frames;
    bool closed = false;
    std::string error;

    Channel channel(pair.parent, {
        [&](Frame&& frame) {
            frames.push_back(std::move(frame));
        },
        [&]() {
            closed = true;
        },
        [&](std::string_view message) {
            error = message;
        },
    }, 256);

    auto one = maxscale::ipc::encode_frame(10, 0, 100, "one");
    auto two = maxscale::ipc::encode_frame(11, 0, 101, "two");

    REQUIRE(write(peer.get(), one.data(), 4) == 4);
    channel.handle_poll_events(nullptr, EPOLLIN, mxb::Pollable::NEW_CALL);
    CHECK(frames.empty());

    one.insert(one.end(), two.begin(), two.end());
    write_all(peer.get(), one, 4);
    channel.handle_poll_events(nullptr, EPOLLIN, mxb::Pollable::NEW_CALL);

    REQUIRE(frames.size() == 2);
    CHECK(frames[0].request_id == 100);
    CHECK(std::string(frames[0].payload.begin(), frames[0].payload.end()) == "one");
    CHECK(frames[1].request_id == 101);
    CHECK(std::string(frames[1].payload.begin(), frames[1].payload.end()) == "two");
    CHECK(error.empty());

    peer.reset();
    channel.handle_poll_events(nullptr, EPOLLIN | EPOLLHUP, mxb::Pollable::NEW_CALL);
    CHECK(closed);
    CHECK(channel.closed());
}

SCENARIO("core IPC channel flushes partial writes")
{
    auto pair = maxscale::ipc::create_socketpair();
    REQUIRE(pair.valid());

    ScopedFd peer(pair.child);
    int sndbuf = 4096;
    REQUIRE(setsockopt(pair.parent, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) == 0);

    Channel channel(pair.parent, {}, 2 * 1024 * 1024);
    std::string payload(1024 * 1024, 'x');
    std::string error;

    REQUIRE(channel.queue_frame(20, 2, 999, payload, &error));
    CHECK(error.empty());

    std::vector<uint8_t> received;
    for (int i = 0; i < 1000 && channel.pending_output_bytes() != 0; ++i)
    {
        channel.handle_poll_events(nullptr, EPOLLOUT, mxb::Pollable::NEW_CALL);
        auto chunk = drain_fd(peer.get());
        received.insert(received.end(), chunk.begin(), chunk.end());
    }

    CHECK(channel.pending_output_bytes() == 0);
    auto frames = decode_all(received, 2 * 1024 * 1024);
    REQUIRE(frames.size() == 1);
    CHECK(frames[0].type == 20);
    CHECK(frames[0].flags == 2);
    CHECK(frames[0].request_id == 999);
    CHECK(frames[0].payload.size() == payload.size());
}
