#include "internal/ipc.hh"

#include <maxbase/assert.hh>
#include <maxbase/string.hh>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include <endian.h>

namespace maxscale::ipc
{
namespace
{
constexpr size_t READ_BUFFER_SIZE = 16 * 1024;

bool would_block(int error)
{
    return error == EAGAIN || error == EWOULDBLOCK;
}

void set_error(std::string* output, std::string_view error)
{
    if (output)
    {
        output->assign(error.data(), error.size());
    }
}

void set_errno_error(std::string* output, std::string_view prefix, int error)
{
    if (output)
    {
        *output = std::string(prefix) + ": " + mxb_strerror(error);
    }
}

void close_fd(int& fd)
{
    if (fd != -1)
    {
        ::close(fd);
        fd = -1;
    }
}

bool set_fd_flags(int fd, std::string* error_out)
{
    auto flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1)
    {
        set_errno_error(error_out, "Failed to set non-blocking mode", errno);
        return false;
    }

    flags = fcntl(fd, F_GETFD, 0);
    if (flags == -1 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1)
    {
        set_errno_error(error_out, "Failed to set close-on-exec mode", errno);
        return false;
    }

    return true;
}

bool create_raw_socketpair(int fds[2], std::string* error_out)
{
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, fds) == 0)
    {
        return true;
    }

    auto flags_error = errno;
    if (flags_error != EINVAL && flags_error != EPROTONOSUPPORT)
    {
        set_errno_error(error_out, "Failed to create IPC socketpair", flags_error);
        return false;
    }

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
    {
        set_errno_error(error_out, "Failed to create IPC socketpair", errno);
        return false;
    }

    if (!set_fd_flags(fds[0], error_out) || !set_fd_flags(fds[1], error_out))
    {
        close_fd(fds[0]);
        close_fd(fds[1]);
        return false;
    }

    return true;
}

uint16_t load_u16(const uint8_t* ptr)
{
    uint16_t value {};
    std::memcpy(&value, ptr, sizeof(value));
    return be16toh(value);
}

uint32_t load_u32(const uint8_t* ptr)
{
    uint32_t value {};
    std::memcpy(&value, ptr, sizeof(value));
    return be32toh(value);
}

uint64_t load_u64(const uint8_t* ptr)
{
    uint64_t value {};
    std::memcpy(&value, ptr, sizeof(value));
    return be64toh(value);
}

void store_u16(uint8_t* ptr, uint16_t value)
{
    value = htobe16(value);
    std::memcpy(ptr, &value, sizeof(value));
}

void store_u32(uint8_t* ptr, uint32_t value)
{
    value = htobe32(value);
    std::memcpy(ptr, &value, sizeof(value));
}

void store_u64(uint8_t* ptr, uint64_t value)
{
    value = htobe64(value);
    std::memcpy(ptr, &value, sizeof(value));
}
}   // namespace

SocketPair create_socketpair(std::string* error_out)
{
    int fds[2] = {-1, -1};
    if (!create_raw_socketpair(fds, error_out))
    {
        return {};
    }

    return {fds[0], fds[1]};
}

bool append_frame(std::vector<uint8_t>* output,
                  uint16_t type,
                  uint16_t flags,
                  uint64_t request_id,
                  const uint8_t* payload,
                  size_t payload_size,
                  std::string* error_out)
{
    mxb_assert(output);

    if (payload_size > std::numeric_limits<uint32_t>::max() - FRAME_HEADER_SIZE)
    {
        set_error(error_out, "IPC frame payload is too large");
        return false;
    }

    if (payload_size && !payload)
    {
        set_error(error_out, "IPC frame payload pointer is null");
        return false;
    }

    const auto frame_len = static_cast<uint32_t>(FRAME_HEADER_SIZE + payload_size);
    const auto old_size = output->size();
    output->resize(old_size + FRAME_LENGTH_SIZE + frame_len);

    auto* ptr = output->data() + old_size;
    store_u32(ptr, frame_len);
    store_u16(ptr + 4, type);
    store_u16(ptr + 6, flags);
    store_u64(ptr + 8, request_id);

    if (payload_size)
    {
        std::memcpy(ptr + FRAME_PREFIX_SIZE, payload, payload_size);
    }

    return true;
}

bool append_frame(std::vector<uint8_t>* output,
                  uint16_t type,
                  uint16_t flags,
                  uint64_t request_id,
                  std::string_view payload,
                  std::string* error_out)
{
    return append_frame(output,
                        type,
                        flags,
                        request_id,
                        reinterpret_cast<const uint8_t*>(payload.data()),
                        payload.size(),
                        error_out);
}

std::vector<uint8_t> encode_frame(uint16_t type, uint16_t flags, uint64_t request_id, std::string_view payload)
{
    std::vector<uint8_t> rval;
    auto ok = append_frame(&rval, type, flags, request_id, payload);
    mxb_assert(ok);
    return rval;
}

FrameDecoder::FrameDecoder(uint32_t max_frame_size)
    : m_max_frame_size(max_frame_size)
{
}

bool FrameDecoder::input(const uint8_t* data,
                         size_t size,
                         std::vector<Frame>* frames,
                         std::string* error_out)
{
    mxb_assert(frames);

    if (size)
    {
        mxb_assert(data);
        m_buffer.insert(m_buffer.end(), data, data + size);
    }

    return decode_buffer(frames, error_out);
}

void FrameDecoder::reset()
{
    m_buffer.clear();
}

bool FrameDecoder::decode_buffer(std::vector<Frame>* frames, std::string* error_out)
{
    size_t offset = 0;

    while (m_buffer.size() - offset >= FRAME_LENGTH_SIZE)
    {
        const auto frame_len = load_u32(m_buffer.data() + offset);
        if (!validate_frame_len(frame_len, error_out))
        {
            reset();
            return false;
        }

        const auto total_len = FRAME_LENGTH_SIZE + static_cast<size_t>(frame_len);
        if (m_buffer.size() - offset < total_len)
        {
            break;
        }

        const auto* ptr = m_buffer.data() + offset + FRAME_LENGTH_SIZE;
        Frame frame;
        frame.type = load_u16(ptr);
        frame.flags = load_u16(ptr + 2);
        frame.request_id = load_u64(ptr + 4);
        frame.payload.assign(ptr + FRAME_HEADER_SIZE, ptr + frame_len);
        frames->push_back(std::move(frame));

        offset += total_len;
    }

    if (offset)
    {
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + offset);
    }

    return true;
}

bool FrameDecoder::validate_frame_len(uint32_t frame_len, std::string* error_out) const
{
    if (frame_len < FRAME_HEADER_SIZE)
    {
        set_error(error_out, "IPC frame length is shorter than the frame header");
        return false;
    }

    if (frame_len > m_max_frame_size)
    {
        set_error(error_out, "IPC frame exceeds the configured maximum size");
        return false;
    }

    return true;
}

Channel::Channel(int fd, Callbacks callbacks, uint32_t max_frame_size)
    : m_fd(fd)
    , m_callbacks(std::move(callbacks))
    , m_decoder(max_frame_size)
{
}

Channel::~Channel()
{
    mxb_assert(!m_worker || m_worker->is_current());
    close();
}

bool Channel::add_to_worker(mxb::Worker* worker)
{
    mxb_assert(worker);
    mxb_assert(!m_worker);
    mxb_assert(m_fd != -1);

    if (worker->add_pollable(poll_events(), this))
    {
        m_worker = worker;
        return true;
    }

    return false;
}

bool Channel::remove_from_worker()
{
    bool rval = true;

    if (m_worker)
    {
        rval = m_worker->remove_pollable(this);
        m_worker = nullptr;
    }

    return rval;
}

void Channel::close()
{
    remove_from_worker();
    close_fd(m_fd);
    m_output.clear();
    m_decoder.reset();
}

bool Channel::queue_frame(uint16_t type,
                          uint16_t flags,
                          uint64_t request_id,
                          std::string_view payload,
                          std::string* error_out)
{
    if (closed())
    {
        set_error(error_out, "IPC channel is closed");
        return false;
    }

    OutputFrame frame;
    if (!append_frame(&frame.data, type, flags, request_id, payload, error_out))
    {
        return false;
    }

    m_output.emplace_back(std::move(frame));
    return !m_worker || m_worker->modify_pollable(poll_events(), this);
}

size_t Channel::pending_output_bytes() const
{
    size_t rval = 0;
    for (const auto& frame : m_output)
    {
        rval += frame.data.size() - frame.offset;
    }
    return rval;
}

int Channel::poll_fd() const
{
    return m_fd;
}

uint32_t Channel::handle_poll_events(mxb::Worker*, uint32_t events, Pollable::Context)
{
    uint32_t actions = 0;

    if (!closed() && (events & EPOLLIN))
    {
        auto status = read_available();
        actions |= mxb::poll_action::READ;
        actions |= status == IoStatus::CLOSED ? mxb::poll_action::HUP : 0;
        actions |= status == IoStatus::ERROR ? mxb::poll_action::ERROR : 0;
    }

    if (!closed() && (events & EPOLLOUT))
    {
        auto status = flush_output();
        actions |= mxb::poll_action::WRITE;
        actions |= status == IoStatus::ERROR ? mxb::poll_action::ERROR : 0;
    }

    if (!closed() && (events & EPOLLERR))
    {
        fail("IPC channel error event");
        actions |= mxb::poll_action::ERROR;
    }

    if (!closed() && (events & (EPOLLHUP | EPOLLRDHUP)))
    {
        close_from_peer();
        actions |= mxb::poll_action::HUP;
    }

    return actions;
}

uint32_t Channel::poll_events() const
{
    auto events = static_cast<uint32_t>(EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR);
    if (!m_output.empty())
    {
        events |= EPOLLOUT;
    }
    return events;
}

Channel::IoStatus Channel::read_available()
{
    std::array<uint8_t, READ_BUFFER_SIZE> buffer;

    while (!closed())
    {
        const auto nread = ::read(m_fd, buffer.data(), buffer.size());

        if (nread > 0)
        {
            auto status = decode_received(buffer.data(), nread);
            if (status != IoStatus::READY)
            {
                return status;
            }
        }
        else if (nread == 0)
        {
            return close_from_peer();
        }
        else if (would_block(errno))
        {
            return IoStatus::READY;
        }
        else
        {
            return fail(std::string("IPC channel read failed: ") + mxb_strerror(errno));
        }
    }

    return IoStatus::CLOSED;
}

Channel::IoStatus Channel::decode_received(const uint8_t* data, size_t size)
{
    std::vector<Frame> frames;
    std::string error;

    if (!m_decoder.input(data, size, &frames, &error))
    {
        return fail(error);
    }

    for (auto& frame : frames)
    {
        if (m_callbacks.on_frame)
        {
            m_callbacks.on_frame(std::move(frame));
        }

        if (closed())
        {
            return IoStatus::CLOSED;
        }
    }

    return IoStatus::READY;
}

Channel::IoStatus Channel::flush_output()
{
    while (!m_output.empty())
    {
        auto& frame = m_output.front();
        auto* ptr = frame.data.data() + frame.offset;
        auto bytes = frame.data.size() - frame.offset;
        auto nwritten = ::write(m_fd, ptr, bytes);

        if (nwritten > 0)
        {
            frame.offset += nwritten;
            if (frame.offset == frame.data.size())
            {
                m_output.pop_front();
            }
        }
        else if (nwritten == -1 && would_block(errno))
        {
            return IoStatus::BLOCKED;
        }
        else
        {
            return fail(std::string("IPC channel write failed: ") + mxb_strerror(errno));
        }
    }

    if (m_worker)
    {
        m_worker->modify_pollable(poll_events(), this);
    }

    return IoStatus::READY;
}

Channel::IoStatus Channel::close_from_peer()
{
    close();

    if (m_callbacks.on_closed)
    {
        m_callbacks.on_closed();
    }

    return IoStatus::CLOSED;
}

Channel::IoStatus Channel::fail(std::string_view error)
{
    close();

    if (m_callbacks.on_error)
    {
        m_callbacks.on_error(error);
    }

    return IoStatus::ERROR;
}
}   // namespace maxscale::ipc
