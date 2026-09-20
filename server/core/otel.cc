#include "internal/otel.hh"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <random>
#include <utility>

#ifdef MXS_HAVE_OPENTELEMETRY
#include <opentelemetry/baggage/propagation/baggage_propagator.h>
#include <opentelemetry/context/context.h>
#include <opentelemetry/context/propagation/composite_propagator.h>
#include <opentelemetry/context/propagation/global_propagator.h>
#include <opentelemetry/context/propagation/text_map_propagator.h>
#include <opentelemetry/exporters/otlp/otlp_http_exporter.h>
#include <opentelemetry/exporters/otlp/otlp_http_exporter_options.h>
#include <opentelemetry/nostd/shared_ptr.h>
#include <opentelemetry/nostd/string_view.h>
#include <opentelemetry/sdk/resource/resource.h>
#include <opentelemetry/sdk/trace/batch_span_processor.h>
#include <opentelemetry/sdk/trace/batch_span_processor_options.h>
#include <opentelemetry/sdk/trace/exporter.h>
#include <opentelemetry/sdk/trace/samplers/always_on.h>
#include <opentelemetry/sdk/trace/tracer_provider.h>
#include <opentelemetry/trace/context.h>
#include <opentelemetry/trace/provider.h>
#include <opentelemetry/trace/propagation/http_trace_context.h>
#include <opentelemetry/trace/span.h>
#include <opentelemetry/trace/span_metadata.h>
#include <opentelemetry/trace/span_startoptions.h>
#include <opentelemetry/trace/tracer.h>
#include <memory>
#include <vector>
#endif

namespace maxscale::otel
{
namespace
{
constexpr const char TRACEPARENT[] = "traceparent";
constexpr const char TRACESTATE[] = "tracestate";
constexpr const char BAGGAGE[] = "baggage";

std::string lower_copy(std::string_view value)
{
    std::string rval(value);
    std::transform(rval.begin(), rval.end(), rval.begin(), [](unsigned char ch) {
        return std::tolower(ch);
    });
    return rval;
}

bool is_disabled()
{
    auto* value = std::getenv("OTEL_SDK_DISABLED");
    if (!value)
    {
        return false;
    }

    auto lower = lower_copy(value);
    return lower == "true" || lower == "1" || lower == "yes" || lower == "on";
}

#ifdef MXS_HAVE_OPENTELEMETRY
namespace context_api = opentelemetry::context;
namespace baggage_api = opentelemetry::baggage;
namespace otlp = opentelemetry::exporter::otlp;
namespace propagation = opentelemetry::context::propagation;
namespace resource = opentelemetry::sdk::resource;
namespace sdktrace = opentelemetry::sdk::trace;
namespace trace_api = opentelemetry::trace;

opentelemetry::nostd::shared_ptr<trace_api::Tracer> s_tracer;
std::once_flag s_init_once;

opentelemetry::nostd::string_view nostd_view(std::string_view value)
{
    return {value.data(), value.size()};
}

class MapCarrier final : public propagation::TextMapCarrier
{
public:
    explicit MapCarrier(TraceCarrier& carrier)
        : m_carrier(carrier)
    {
    }

    opentelemetry::nostd::string_view Get(opentelemetry::nostd::string_view key) const noexcept override
    {
        auto lower = lower_copy(std::string_view(key.data(), key.size()));
        auto it = m_carrier.find(lower);
        return it == m_carrier.end()
            ? opentelemetry::nostd::string_view()
            : opentelemetry::nostd::string_view(it->second.data(), it->second.size());
    }

    void Set(opentelemetry::nostd::string_view key, opentelemetry::nostd::string_view value) noexcept override
    {
        m_carrier[lower_copy(std::string_view(key.data(), key.size()))] = std::string(value.data(), value.size());
    }

    bool Keys(opentelemetry::nostd::function_ref<bool(opentelemetry::nostd::string_view)> callback)
        const noexcept override
    {
        for (const auto& [key, value] : m_carrier)
        {
            static_cast<void>(value);
            if (!callback(opentelemetry::nostd::string_view(key.data(), key.size())))
            {
                return false;
            }
        }
        return true;
    }

private:
    TraceCarrier& m_carrier;
};

void init_sdk()
{
    if (is_disabled())
    {
        return;
    }

    auto service_name = std::string("maxscale");
    if (auto* configured = std::getenv("OTEL_SERVICE_NAME"); configured && *configured)
    {
        service_name = configured;
    }

    auto exporter = std::unique_ptr<sdktrace::SpanExporter>(new otlp::OtlpHttpExporter());
    sdktrace::BatchSpanProcessorOptions processor_options;
    auto processor = std::unique_ptr<sdktrace::SpanProcessor>(
        new sdktrace::BatchSpanProcessor(std::move(exporter), processor_options));

    auto provider = opentelemetry::nostd::shared_ptr<trace_api::TracerProvider>(
        new sdktrace::TracerProvider(
            std::move(processor),
            resource::Resource::Create({{"service.name", service_name}}),
            std::unique_ptr<sdktrace::Sampler>(new sdktrace::AlwaysOnSampler())));
    trace_api::Provider::SetTracerProvider(provider);

    std::vector<std::unique_ptr<propagation::TextMapPropagator>> propagators;
    propagators.emplace_back(new trace_api::propagation::HttpTraceContext());
    propagators.emplace_back(new baggage_api::propagation::BaggagePropagator());
    propagation::GlobalTextMapPropagator::SetGlobalPropagator(
        opentelemetry::nostd::shared_ptr<propagation::TextMapPropagator>(
            new propagation::CompositePropagator(std::move(propagators))));

    s_tracer = provider->GetTracer("maxscale");
}

opentelemetry::nostd::shared_ptr<trace_api::Tracer> tracer()
{
    std::call_once(s_init_once, init_sdk);
    return s_tracer;
}
#endif

bool is_hex(std::string_view value)
{
    return std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return std::isxdigit(ch) != 0;
    });
}

std::string random_hex(size_t chars)
{
    static thread_local std::random_device rd;
    static thread_local std::mt19937_64 gen(rd());

    constexpr char HEX[] = "0123456789abcdef";
    std::string rval(chars, '0');
    for (auto& ch : rval)
    {
        ch = HEX[gen() & 0x0f];
    }

    if (std::all_of(rval.begin(), rval.end(), [](char ch) {
        return ch == '0';
    }))
    {
        rval.back() = '1';
    }

    return rval;
}

bool parse_traceparent(std::string_view traceparent,
                       std::string* trace_id,
                       std::string* trace_flags)
{
    if (traceparent.size() != 55
        || traceparent.substr(0, 3) != "00-"
        || traceparent[35] != '-'
        || traceparent[52] != '-')
    {
        return false;
    }

    auto tid = traceparent.substr(3, 32);
    auto sid = traceparent.substr(36, 16);
    auto flags = traceparent.substr(53, 2);
    if (!is_hex(tid) || !is_hex(sid) || !is_hex(flags))
    {
        return false;
    }

    if (tid == "00000000000000000000000000000000" || sid == "0000000000000000")
    {
        return false;
    }

    *trace_id = lower_copy(tid);
    *trace_flags = lower_copy(flags);
    return true;
}

TraceCarrier child_context(const TraceCarrier& parent)
{
    if (is_disabled())
    {
        return {};
    }

    std::string trace_id;
    std::string trace_flags {"01"};

    if (auto it = parent.find(TRACEPARENT); it == parent.end()
        || !parse_traceparent(it->second, &trace_id, &trace_flags))
    {
        trace_id = random_hex(32);
    }

    TraceCarrier rval;
    rval.emplace(TRACEPARENT, "00-" + trace_id + "-" + random_hex(16) + "-" + trace_flags);

    if (auto it = parent.find(TRACESTATE); it != parent.end() && !it->second.empty())
    {
        rval.emplace(TRACESTATE, it->second);
    }

    if (auto it = parent.find(BAGGAGE); it != parent.end() && !it->second.empty())
    {
        rval.emplace(BAGGAGE, it->second);
    }

    return rval;
}
}

struct NativeSpan
{
#ifdef MXS_HAVE_OPENTELEMETRY
    opentelemetry::nostd::shared_ptr<trace_api::Span> span;
#endif
};

Span::Span(TraceCarrier context)
    : m_context(std::move(context))
{
}

Span::Span(TraceCarrier context, std::unique_ptr<NativeSpan> native)
    : m_context(std::move(context))
    , m_native(std::move(native))
{
}

Span::~Span()
{
    end();
}

void Span::set_attribute(std::string_view key, std::string_view value)
{
#ifdef MXS_HAVE_OPENTELEMETRY
    if (m_native && m_native->span && !m_ended)
    {
        m_native->span->SetAttribute(nostd_view(key), std::string(value));
    }
#else
    static_cast<void>(key);
    static_cast<void>(value);
#endif
}

void Span::set_attribute(std::string_view key, int64_t value)
{
#ifdef MXS_HAVE_OPENTELEMETRY
    if (m_native && m_native->span && !m_ended)
    {
        m_native->span->SetAttribute(nostd_view(key), value);
    }
#else
    static_cast<void>(key);
    static_cast<void>(value);
#endif
}

void Span::set_status_ok()
{
#ifdef MXS_HAVE_OPENTELEMETRY
    if (m_native && m_native->span && !m_ended)
    {
        m_native->span->SetStatus(trace_api::StatusCode::kOk);
    }
#endif
}

void Span::set_status_error(std::string_view message)
{
#ifdef MXS_HAVE_OPENTELEMETRY
    if (m_native && m_native->span && !m_ended)
    {
        auto summary = message.empty() ? std::string("error") : std::string(message.substr(0, 160));
        if (message.find('{') != std::string_view::npos || message.find('\n') != std::string_view::npos)
        {
            summary = "error";
        }
        m_native->span->SetStatus(trace_api::StatusCode::kError, summary);
    }
#else
    static_cast<void>(message);
#endif
}

void Span::end()
{
    if (!m_ended)
    {
#ifdef MXS_HAVE_OPENTELEMETRY
        if (m_native && m_native->span)
        {
            m_native->span->End();
        }
#endif
        m_ended = true;
    }
}

TraceCarrier extract_trace_context(const std::map<std::string, std::string>& headers)
{
    TraceCarrier rval;

    for (const auto& [key, value] : headers)
    {
        auto lower = lower_copy(key);
        if (lower == TRACEPARENT || lower == TRACESTATE || lower == BAGGAGE)
        {
            rval.emplace(std::move(lower), value);
        }
    }

    if (rval.find(TRACEPARENT) == rval.end())
    {
        rval.erase(TRACESTATE);
        if (rval.find(BAGGAGE) == rval.end())
        {
            rval.clear();
        }
    }

    return rval;
}

std::shared_ptr<Span> start_span(std::string_view name,
                                 const TraceCarrier& parent,
                                 const std::map<std::string, std::string>& attributes)
{
#ifdef MXS_HAVE_OPENTELEMETRY
    if (auto native_tracer = tracer())
    {
        auto parent_copy = parent;
        MapCarrier parent_carrier(parent_copy);
        auto parent_context = context_api::Context();
        auto propagator = propagation::GlobalTextMapPropagator::GetGlobalPropagator();
        auto extracted_context = propagator->Extract(parent_carrier, parent_context);

        trace_api::StartSpanOptions options;
        options.parent = extracted_context;

        auto native_span = native_tracer->StartSpan(nostd_view(name), options);
        auto context_with_span = trace_api::SetSpan(extracted_context, native_span);

        TraceCarrier injected;
        MapCarrier injected_carrier(injected);
        propagator->Inject(injected_carrier, context_with_span);

        auto native = std::make_unique<NativeSpan>();
        native->span = std::move(native_span);
        auto span = std::make_shared<Span>(std::move(injected), std::move(native));
        for (const auto& [key, value] : attributes)
        {
            span->set_attribute(key, value);
        }
        return span;
    }
#else
    static_cast<void>(attributes);
#endif

    auto span = std::make_shared<Span>(child_context(parent));
    for (const auto& [key, value] : attributes)
    {
        span->set_attribute(key, value);
    }
    return span;
}

TraceCarrier span_context(const std::shared_ptr<Span>& span, const TraceCarrier& fallback)
{
    return span && !span->context().empty() ? span->context() : fallback;
}
}
