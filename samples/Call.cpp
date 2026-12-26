#include <minibinder/Binder.h>
#include <minibinder/Parcel.h>
#include <minibinder/Services.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <concepts>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iostream>
#include <memory>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace minibinder;

static constexpr std::string_view USAGE =
    R"(Usage: Call <service> <code> [<type> <value> | <type>.. [<item>]... .]...
       Call --list

Call a service with the given arguments and dump its reply.

Types:
  i8 i16 i32 i64    signed integer, decimal or 0x hex
  u8 u16 u32 u64    unsigned integer, decimal or 0x hex
  bool              true, false, 1 or 0
  str               string
  binder            name of a registered service, sent as a binder

Add ".." to a type to send an array: every argument up to a lone "." is an item.
To send an item that is only dots, add one more: ".." sends "." and so on.

Example:
  Call PongService 0 i32 -5 u16.. 5 3 3 . str.. hello sir two,items .

Arrays are written as a u32 count followed by the items: packed for integers and
bool (one byte each), one after the other for str and binder.
)";

// The command line is wrong, as opposed to the call failing.
struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

template <std::integral T> static T parseInteger(std::string_view text) {
    std::string digits(text);
    int base = 10;
    std::size_t prefix = digits.starts_with('-') ? 1 : 0;
    if (digits.compare(prefix, 2, "0x") == 0 ||
        digits.compare(prefix, 2, "0X") == 0) {
        digits.erase(prefix, 2);
        base = 16;
    }

    T value;
    const char *end = digits.data() + digits.size();
    auto [parsed, error] = std::from_chars(digits.data(), end, value, base);
    if (error == std::errc::result_out_of_range)
        throw UsageError(std::format("'{}' is out of range", text));
    if (error != std::errc() || parsed != end)
        throw UsageError(std::format("'{}' is not a valid integer", text));
    return value;
}

static bool parseBoolean(std::string_view text) {
    if (text == "true" || text == "1")
        return true;
    if (text == "false" || text == "0")
        return false;
    throw UsageError(std::format("'{}' is not a valid bool", text));
}

static std::string_view parseString(std::string_view text) {
    return text;
}

static std::shared_ptr<Binder> findService(std::string_view name) {
    auto service = Services::getService(name);
    if (!service)
        throw std::runtime_error(std::format("service '{}' not found", name));
    return service;
}

using Items = std::vector<std::string_view>;

// Parse the items and write them, as a range if it's an array or else as a value.
template <auto PARSE, auto WRITE>
static void writeItems(Parcel &parcel, const Items &items, bool isArray) {
    if (!isArray) {
        (parcel.*WRITE)(PARSE(items[0]));
        return;
    }

    std::vector<decltype(PARSE(items[0]))> values;
    for (auto item : items)
        values.push_back(PARSE(item));
    parcel.writeRange(values);
}

struct ArgumentType {
    std::string_view name;
    void (*write)(Parcel &parcel, const Items &items, bool isArray);
};

static constexpr ArgumentType ARGUMENT_TYPES[] = {
    { "i8", writeItems<parseInteger<std::int8_t>, &Parcel::writeInt8> },
    { "u8", writeItems<parseInteger<std::uint8_t>, &Parcel::writeUint8> },
    { "i16", writeItems<parseInteger<std::int16_t>, &Parcel::writeInt16> },
    { "u16", writeItems<parseInteger<std::uint16_t>, &Parcel::writeUint16> },
    { "i32", writeItems<parseInteger<std::int32_t>, &Parcel::writeInt32> },
    { "u32", writeItems<parseInteger<std::uint32_t>, &Parcel::writeUint32> },
    { "i64", writeItems<parseInteger<std::int64_t>, &Parcel::writeInt64> },
    { "u64", writeItems<parseInteger<std::uint64_t>, &Parcel::writeUint64> },
    { "bool", writeItems<parseBoolean, &Parcel::writeBoolean> },
    { "str", writeItems<parseString, &Parcel::writeString> },
    { "binder", writeItems<findService, &Parcel::writeBinder> },
};

// Write the argument at the front of args and remove it from there.
static void writeArgument(Parcel &parcel, std::span<const std::string_view> &args) {
    static constexpr std::string_view ARRAY_SUFFIX = "..";
    static constexpr std::string_view ARRAY_END = ".";

    std::string_view type = args.front();
    args = args.subspan(1);

    std::string_view name = type;
    bool isArray = name.ends_with(ARRAY_SUFFIX);
    if (isArray)
        name.remove_suffix(ARRAY_SUFFIX.size());

    auto it = std::ranges::find(ARGUMENT_TYPES, name, &ArgumentType::name);
    if (it == std::end(ARGUMENT_TYPES))
        throw UsageError(std::format("unknown type '{}'", type));

    Items items;
    if (isArray) {
        auto end = std::ranges::find(args, ARRAY_END);
        if (end == args.end())
            throw UsageError(std::format("array '{}' has no closing '.'", type));
        for (auto item : std::ranges::subrange(args.begin(), end)) {
            // Only dots, and more than the one that ends the array: unescape.
            if (!item.empty() && item.find_first_not_of('.') == item.npos)
                item.remove_suffix(1);
            items.push_back(item);
        }
        args = args.subspan(items.size() + 1);
    } else {
        if (args.empty())
            throw UsageError(std::format("type '{}' has no value", type));
        items.push_back(args.front());
        args = args.subspan(1);
    }
    it->write(parcel, items, isArray);
}

static std::string describeError(std::int32_t error) {
    return std::format("{} ({})", std::strerror(std::abs(error)), error);
}

static void printReply(const Parcel &reply) {
    static constexpr std::uint32_t BYTES_PER_LINE = 16;

    std::cout << std::format("Reply: {} bytes, {} binders\n", reply.size(),
                             reply.offsetsSize());
    for (std::uint32_t line = 0; line < reply.size(); line += BYTES_PER_LINE) {
        std::string hex, text;
        std::uint32_t end = std::min(line + BYTES_PER_LINE, reply.size());
        for (std::uint32_t i = line; i < end; i++) {
            std::uint8_t byte = reply.data()[i];
            hex += std::format("{:02x} ", byte);
            text += std::isprint(byte) ? static_cast<char>(byte) : '.';
        }
        std::cout << std::format("  {:08x}: {:<{}} {}\n", line, hex,
                                 BYTES_PER_LINE * 3, text);
    }
    for (std::uint32_t i = 0; i < reply.offsetsSize(); i++)
        std::cout << std::format("  binder at {:08x}\n", reply.offsets()[i]);
}

static void listServices() {
    auto names = Services::getServiceNames();
    if (!names)
        throw std::runtime_error("could not get the service names");
    std::ranges::sort(*names);
    for (const auto &name : *names)
        std::cout << name << '\n';
}

static void callService(std::span<const std::string_view> args) {
    if (args.size() < 2)
        throw UsageError("expected a service and a code");

    auto name = args[0];
    auto code = parseInteger<std::uint32_t>(args[1]);
    args = args.subspan(2);

    auto data = std::make_unique<Parcel>();
    while (!args.empty())
        writeArgument(*data, args);

    auto reply = findService(name)->transact(code, std::move(data), 0);
    if (!reply)
        throw std::runtime_error("no reply");
    if (reply->error())
        throw std::runtime_error("call failed: " + describeError(reply->error()));
    printReply(*reply);
}

int main(int argc, char **argv) {
    std::vector<std::string_view> args(argv + 1, argv + argc);

    if (args.size() == 1 && (args[0] == "--help" || args[0] == "-h")) {
        std::cout << USAGE;
        return 0;
    }

    try {
        if (args.size() == 1 && args[0] == "--list")
            listServices();
        else
            callService(args);
    } catch (const UsageError &e) {
        std::cerr << "Call: " << e.what() << "\nTry 'Call --help'." << std::endl;
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "Call: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
