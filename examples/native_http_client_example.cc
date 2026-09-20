#include <native_http/native_http_client.hh>

#include <maxbase/log.hh>
#include <maxbase/maxbase.hh>
#include <maxbase/worker.hh>

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

namespace
{
namespace nh = maxscale::native_http;

int run_request(std::string url, std::string body)
{
    if (!nh::init())
    {
        std::cerr << "native_http init failed" << std::endl;
        return 1;
    }

    mxb::Worker worker;
    std::shared_ptr<nh::Client> client;
    std::optional<nh::Completion> completion;
    std::string error;

    worker.execute([&]() {
        nh::Request request;
        request.url = std::move(url);
        request.body = std::move(body);
        request.config.headers["Content-Type"] = "application/json";

        client = nh::Client::create(&worker,
                                    std::move(request),
                                    [&](nh::Completion result) {
                                        completion = std::move(result);
                                        worker.shutdown();
                                    },
                                    &error);

        if (!client || !client->start(&error))
        {
            worker.shutdown();
        }
    }, mxb::Worker::EXECUTE_QUEUED);

    worker.run();
    client.reset();
    nh::finish();

    if (!error.empty())
    {
        std::cerr << "request setup failed: " << error << std::endl;
        return 1;
    }

    if (!completion)
    {
        std::cerr << "request did not produce a completion" << std::endl;
        return 1;
    }

    if (std::holds_alternative<nh::Error>(*completion))
    {
        const auto& transport_error = std::get<nh::Error>(*completion);
        std::cerr << "transport error " << transport_error.code << ": "
                  << transport_error.message << std::endl;
        return 1;
    }

    const auto& response = std::get<nh::Response>(*completion);
    std::cout << "status: " << response.code << '\n'
              << "content-type: " << response.content_type << '\n'
              << "headers:" << '\n';

    for (const auto& [key, value] : response.headers)
    {
        std::cout << "  " << key << ": " << value << '\n';
    }

    std::cout << "body:" << '\n' << response.body << std::endl;
    return 0;
}
}

int main(int argc, char** argv)
{
    mxb::MaxBase mxb(MXB_LOG_TARGET_STDOUT);

    if (argc < 2 || argc > 3)
    {
        std::cerr << "usage: native_http_client_example <url> [json-body]" << std::endl;
        return 1;
    }

    auto url = std::string(argv[1]);
    auto body = argc == 3 ? std::string(argv[2]) : std::string(R"({"hello":"world"})");
    return run_request(std::move(url), std::move(body));
}
