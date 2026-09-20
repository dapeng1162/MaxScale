#pragma once

#include <maxbase/worker.hh>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace maxscale::ipc
{
constexpr uint32_t DEFAULT_MAX_FRAME_SIZE = 16 * 1024 * 1024;
constexpr size_t   FRAME_LENGTH_SIZE = 4;
constexpr size_t   FRAME_HEADER_SIZE = 12;
constexpr size_t   FRAME_PREFIX_SIZE = FRAME_LENGTH_SIZE + FRAME_HEADER_SIZE;

struct SocketPair
{
    int parent {-1};
    int child  {-1};

    bool valid() const
    {
        return parent != -1 && child != -1;
    }
};

struct Frame
{
    uint16_t             type {0};
    uint16_t             flags {0};
    uint64_t             request_id {0};
    std::vector<uint8_t> payload;
};

SocketPair create_socketpair(std::string* error_out = nullptr);

bool append_frame(std::vector<uint8_t>* output,
                  uint16_t type,
                  uint16_t flags,
                  uint64_t request_id,
                  const uint8_t* payload,
                  size_t payload_size,
                  std::string* error_out = nullptr);

bool append_frame(std::vector<uint8_t>* output,
                  uint16_t type,
                  uint16_t flags,
                  uint64_t request_id,
                  std::string_view payload,
                  std::string* error_out = nullptr);

std::vector<uint8_t> encode_frame(uint16_t type,
                                  uint16_t flags,
                                  uint64_t request_id,
                                  std::string_view payload = {});

class FrameDecoder
{
public:
    explicit FrameDecoder(uint32_t max_frame_size = DEFAULT_MAX_FRAME_SIZE);

    bool input(const uint8_t* data, size_t size, std::vector<Frame>* frames, std::string* error_out = nullptr);
    void reset();

    size_t buffered_bytes() const
    {
        return m_buffer.size();
    }

private:
    bool decode_buffer(std::vector<Frame>* frames, std::string* error_out);
    bool validate_frame_len(uint32_t frame_len, std::string* error_out) const;

    uint32_t             m_max_frame_size {DEFAULT_MAX_FRAME_SIZE};
    std::vector<uint8_t> m_buffer;
};

class Channel final : public mxb::Pollable
{
public:
    using FrameCallback = std::function<void(Frame&&)>;
    using CloseCallback = std::function<void()>;
    using ErrorCallback = std::function<void(std::string_view)>;

    struct Callbacks
    {
        FrameCallback on_frame;
        CloseCallback on_closed;
        ErrorCallback on_error;
    };

    explicit Channel(int fd,
                     Callbacks callbacks,
                     uint32_t max_frame_size = DEFAULT_MAX_FRAME_SIZE);
    ~Channel() override;

    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    bool add_to_worker(mxb::Worker* worker);
    bool remove_from_worker();
    void close();

    bool queue_frame(uint16_t type,
                     uint16_t flags,
                     uint64_t request_id,
                     std::string_view payload = {},
                     std::string* error_out = nullptr);

    bool closed() const
    {
        return m_fd == -1;
    }

    size_t pending_output_bytes() const;

    int      poll_fd() const override;
    uint32_t handle_poll_events(mxb::Worker* worker, uint32_t events, Pollable::Context context) override;

private:
    struct OutputFrame
    {
        std::vector<uint8_t> data;
        size_t               offset {0};
    };

    enum class IoStatus
    {
        READY,
        BLOCKED,
        CLOSED,
        ERROR,
    };

    uint32_t poll_events() const;
    IoStatus read_available();
    IoStatus decode_received(const uint8_t* data, size_t size);
    IoStatus flush_output();
    IoStatus close_from_peer();
    IoStatus fail(std::string_view error);

    int                     m_fd {-1};
    mxb::Worker*            m_worker {nullptr};     // Worker whose epoll owns m_fd.
    Callbacks               m_callbacks;
    FrameDecoder            m_decoder;
    std::deque<OutputFrame> m_output;
};
}   // namespace maxscale::ipc
