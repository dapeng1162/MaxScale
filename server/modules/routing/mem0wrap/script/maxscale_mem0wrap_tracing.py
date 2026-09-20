from __future__ import annotations

import logging
import os
from contextlib import contextmanager
from typing import Any, Iterator


logger = logging.getLogger(__name__)

_initialized = False
_warned_missing = False
_otel_available = False
_trace = None
_context = None
_Status = None
_StatusCode = None
_SpanKind = None
_tracer = None
_trace_propagator = None
_baggage_propagator = None


def _disabled() -> bool:
    return os.environ.get("OTEL_SDK_DISABLED", "").lower() in {"true", "1", "yes", "on"}


def _warn_missing(message: str) -> None:
    global _warned_missing
    if not _warned_missing:
        logger.warning("mem0wrap OpenTelemetry disabled: %s", message)
        _warned_missing = True


def setup_tracing() -> None:
    global _initialized
    global _otel_available
    global _trace
    global _context
    global _Status
    global _StatusCode
    global _SpanKind
    global _tracer
    global _trace_propagator
    global _baggage_propagator

    if _initialized:
        return
    _initialized = True

    if _disabled():
        return

    try:
        from opentelemetry import context, trace
        from opentelemetry.baggage.propagation import W3CBaggagePropagator
        from opentelemetry.sdk.resources import Resource
        from opentelemetry.sdk.trace import TracerProvider
        from opentelemetry.sdk.trace.export import BatchSpanProcessor
        from opentelemetry.trace import SpanKind, Status, StatusCode
        from opentelemetry.trace.propagation.tracecontext import TraceContextTextMapPropagator
    except Exception as exc:
        _warn_missing(str(exc))
        return

    _trace = trace
    _context = context
    _Status = Status
    _StatusCode = StatusCode
    _SpanKind = SpanKind
    _trace_propagator = TraceContextTextMapPropagator()
    _baggage_propagator = W3CBaggagePropagator()

    try:
        from opentelemetry.exporter.otlp.proto.http.trace_exporter import OTLPSpanExporter

        service_name = os.environ.get("OTEL_SERVICE_NAME") or "maxscale-mem0wrap-worker"
        provider = TracerProvider(resource=Resource.create({"service.name": service_name}))
        provider.add_span_processor(BatchSpanProcessor(OTLPSpanExporter()))
        trace.set_tracer_provider(provider)
    except Exception as exc:
        logger.warning("mem0wrap OpenTelemetry exporter setup failed: %s", exc)

    _tracer = trace.get_tracer("maxscale.mem0wrap")
    _otel_available = True
    _instrument_optional_clients()


def _instrument_optional_clients() -> None:
    for module_name, class_name in (
        ("opentelemetry.instrumentation.httpx", "HTTPXClientInstrumentor"),
        ("opentelemetry.instrumentation.psycopg", "PsycopgInstrumentor"),
        ("opentelemetry.instrumentation.psycopg2", "Psycopg2Instrumentor"),
    ):
        try:
            module = __import__(module_name, fromlist=[class_name])
            getattr(module, class_name)().instrument()
        except Exception as exc:
            logger.debug("mem0wrap optional OpenTelemetry instrumentation skipped for %s: %s", module_name, exc)


def extract_context(carrier: dict[str, str] | None):
    setup_tracing()
    if not _otel_available or not carrier:
        return None

    ctx = _trace_propagator.extract(carrier=carrier)
    return _baggage_propagator.extract(carrier=carrier, context=ctx)


def span_kind(name: str):
    setup_tracing()
    return getattr(_SpanKind, name, None) if _SpanKind else None


def _clean_attributes(attributes: dict[str, Any] | None) -> dict[str, Any]:
    clean = {}
    for key, value in (attributes or {}).items():
        if value is None:
            continue
        if isinstance(value, (str, bool, int, float)):
            clean[key] = value
        else:
            clean[key] = str(value)
    return clean


@contextmanager
def start_span(name: str,
               *,
               attributes: dict[str, Any] | None = None,
               context=None,
               kind=None) -> Iterator[Any]:
    setup_tracing()
    if not _otel_available or _tracer is None:
        yield None
        return

    span_args = {
        "attributes": _clean_attributes(attributes),
    }
    if context is not None:
        span_args["context"] = context
    if kind is not None:
        span_args["kind"] = kind

    with _tracer.start_as_current_span(name, **span_args) as span:
        try:
            yield span
        except Exception as exc:
            span.record_exception(exc)
            span.set_status(_Status(_StatusCode.ERROR, str(exc)))
            raise


def set_span_error(span, message: str) -> None:
    if span is not None and _Status is not None and _StatusCode is not None:
        span.set_status(_Status(_StatusCode.ERROR, message))


def current_span():
    setup_tracing()
    if not _otel_available or _trace is None:
        return None
    return _trace.get_current_span()
