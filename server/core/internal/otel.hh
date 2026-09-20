#pragma once

#include <map>
#include <memory>
#include <cstdint>
#include <string>
#include <string_view>

namespace maxscale::otel
{
using TraceCarrier = std::map<std::string, std::string>;

struct NativeSpan;

class Span final
{
public:
    explicit Span(TraceCarrier context);
    Span(TraceCarrier context, std::unique_ptr<NativeSpan> native);
    ~Span();

    Span(const Span&) = delete;
    Span& operator=(const Span&) = delete;

    void set_attribute(std::string_view key, std::string_view value);
    void set_attribute(std::string_view key, int64_t value);
    void set_status_ok();
    void set_status_error(std::string_view message);
    void end();

    const TraceCarrier& context() const
    {
        return m_context;
    }

private:
    TraceCarrier                m_context;
    std::unique_ptr<NativeSpan> m_native;
    bool                        m_ended {false};
};

TraceCarrier extract_trace_context(const std::map<std::string, std::string>& headers);

std::shared_ptr<Span> start_span(std::string_view name,
                                 const TraceCarrier& parent = {},
                                 const std::map<std::string, std::string>& attributes = {});

TraceCarrier span_context(const std::shared_ptr<Span>& span, const TraceCarrier& fallback = {});
}
