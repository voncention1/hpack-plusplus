#include <expected.hpp>

#include <cassert>
#include <memory>
#include <string>

int main() {
    using R = hpack::Expected<std::string, std::string>;

    R r = std::string("hello");
    const R e = hpack::Unexpected{std::string("bad")};

    auto n = r.and_then([](const std::string& s)
            -> hpack::Expected<std::size_t, std::string> { return s.size(); });
    assert(n && *n == 5);

    auto rec = e.or_else([](const std::string&) { return R(std::string("recovered")); });
    assert(rec && *rec == "recovered");

    auto te = e.transform_error([](const std::string& s) { return s.size(); });
    assert(!te && te.error() == 3);

    r = e;                      // value -> error
    assert(!r && r.error() == "bad");
    r = std::string("again");   // error -> value
    assert(r && *r == "again");

    // Move-only type
    hpack::Expected<std::unique_ptr<int>, int> p = std::make_unique<int>(7);
    auto q = std::move(p);
    assert(q && **q == 7);

    // constexpr
    static_assert(hpack::Expected<int, int>{2}
                      .transform([](int x) { return x * 2; })
                      .value_or(0) == 4);
}