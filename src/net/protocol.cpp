#include "net/protocol.hpp"

#include <algorithm>
#include <concepts>
#include <format>
#include <type_traits>
#include <utility>

namespace lvr::net {

namespace {

constexpr std::size_t kMostInputs = 64;  // in one message: more than the window ever leaves unacknowledged
constexpr std::size_t kMostString = 64;  // a build's commit, a name, why one was refused
constexpr std::size_t kMostNames = kMostPlayers;
constexpr std::size_t kMostState = std::size_t{8} << 20U;  // a game's state for one joining: far less than this
constexpr std::size_t kMostPresence = 32;  // the changes of who is there a joiner is told of: a few at most
constexpr std::size_t kMostParts = 64;     // the messages of a bundle: a pass's to one machine
constexpr std::size_t kMostPart = 4096;    // one of them: an Inputs is the largest

class Out {
  public:
    explicit Out(std::vector<std::uint8_t>& bytes) noexcept : bytes_{&bytes} {}
    template <typename T>
        requires(std::is_integral_v<T> && !std::same_as<T, bool>)
    void operator()(T value) {
        const auto bits = static_cast<std::uint64_t>(static_cast<std::make_unsigned_t<T>>(value));
        for (std::size_t byte = 0; byte < sizeof(T); ++byte) {
            bytes_->push_back(static_cast<std::uint8_t>(bits >> (8 * byte)));
        }
    }
    void operator()(const std::string& text) {
        const std::size_t length = std::min(text.size(), kMostString);
        (*this)(static_cast<std::uint8_t>(length));
        bytes_->insert(bytes_->end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length));
    }
    void operator()(bool value) { (*this)(static_cast<std::uint8_t>(value ? 1 : 0)); }
    void operator()(const Input& input) { bytes_->insert(bytes_->end(), input.bytes.begin(), input.bytes.end()); }
    void operator()(const Presence& change) {
        (*this)(change.player);
        (*this)(change.at);
        (*this)(change.there);
    }
    template <std::size_t Count>
    void operator()(const std::array<std::uint16_t, Count>& values) {
        for (const std::uint16_t value : values) {
            (*this)(value);
        }
    }
    // A list: how many in a byte (`most` at most: the rest is left out), then each.
    template <typename T>
    void list(const std::vector<T>& items, std::size_t most) {
        const std::size_t count = std::min(items.size(), most);
        (*this)(static_cast<std::uint8_t>(count));
        for (std::size_t i = 0; i < count; ++i) {
            (*this)(items[i]);
        }
    }
    void operator()(const std::vector<std::uint8_t>& bytes) {
        (*this)(static_cast<std::uint32_t>(std::min(bytes.size(), kMostState)));
        bytes_->insert(bytes_->end(), bytes.begin(),
                       bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), kMostState)));
    }

  private:
    std::vector<std::uint8_t>* bytes_;
};

class In {
  public:
    explicit In(std::span<const std::uint8_t> bytes) noexcept : bytes_{bytes} {}
    template <typename T>
        requires(std::is_integral_v<T> && !std::same_as<T, bool>)
    void operator()(T& value) {
        std::uint64_t bits = 0;
        for (std::size_t byte = 0; byte < sizeof(T); ++byte) {
            bits |= std::uint64_t{next()} << (8 * byte);
        }
        value = static_cast<T>(static_cast<std::make_unsigned_t<T>>(bits));
    }
    void operator()(bool& value) {
        std::uint8_t byte = 0;
        (*this)(byte);
        value = byte != 0;
    }
    void operator()(std::string& text) {
        std::uint8_t length = 0;
        (*this)(length);
        text.clear();
        if (length > kMostString) {
            ok_ = false;
            return;
        }
        for (std::uint8_t i = 0; i < length; ++i) {
            text.push_back(static_cast<char>(next()));
        }
    }
    void operator()(Input& input) {
        for (std::uint8_t& byte : input.bytes) {
            byte = next();
        }
    }
    void operator()(std::vector<std::uint8_t>& bytes) {
        std::uint32_t length = 0;
        (*this)(length);
        if (length > kMostState || length > bytes_.size() - std::min(at_, bytes_.size())) {
            ok_ = false;
            return;
        }
        bytes.assign(bytes_.begin() + static_cast<std::ptrdiff_t>(at_),
                     bytes_.begin() + static_cast<std::ptrdiff_t>(at_ + length));
        at_ += length;
    }
    void operator()(Presence& change) {
        (*this)(change.player);
        (*this)(change.at);
        (*this)(change.there);
    }
    template <std::size_t Count>
    void operator()(std::array<std::uint16_t, Count>& values) {
        for (std::uint16_t& value : values) {
            (*this)(value);
        }
    }
    // A list: more than `most` is not one of ours.
    template <typename T>
    void list(std::vector<T>& items, std::size_t most) {
        std::uint8_t count = 0;
        (*this)(count);
        if (count > most) {
            ok_ = false;
            return;
        }
        items.resize(count);
        for (T& item : items) {
            (*this)(item);
        }
    }
    bool done() const noexcept { return ok_ && at_ == bytes_.size(); }
    bool ok() const noexcept { return ok_; }

  private:
    std::uint8_t next() {
        if (at_ >= bytes_.size()) {
            ok_ = false;
            return 0;
        }
        return bytes_[at_++];
    }
    std::span<const std::uint8_t> bytes_;
    std::size_t at_ = 0;
    bool ok_ = true;
};

// Each message's fields, in order, written or read the same way.
template <typename Io>
void fields(Io& io, auto& message) {
    using M = std::remove_cvref_t<decltype(message)>;
    if constexpr (std::is_same_v<M, Hello>) {
        io(message.protocol);
        io(message.state_version);
        io(message.build);
        io(message.game);
        io(message.name);
    } else if constexpr (std::is_same_v<M, Refused>) {
        io(message.why);
    } else if constexpr (std::is_same_v<M, Welcome>) {
        io(message.player);
    } else if constexpr (std::is_same_v<M, Hash>) {
        io(message.game);
        io(message.player);
        io(message.step);
        io(message.hash);
        io(message.resyncs);
    } else if constexpr (std::is_same_v<M, Resync>) {
        io(message.game);
        io(message.player);
        io(message.step);
        io(message.resyncs);
        io(message.state);
    } else if constexpr (std::is_same_v<M, Leave>) {
        io(message.player);
        io(message.from);
    } else if constexpr (std::is_same_v<M, Status>) {
        io(message.game);
        io(message.player);
        io(message.step);
        io(message.advantage);
        for (auto& knows : message.knows) {
            io(knows);
        }
        for (auto& network : message.network) {
            io(network);
        }
        for (auto& engine : message.engine) {
            io(engine);
        }
    } else if constexpr (std::is_same_v<M, Echo> || std::is_same_v<M, Echoed>) {
        io(message.sent);
    } else if constexpr (std::is_same_v<M, Arrive>) {
        io(message.player);
        io(message.at);
        io(message.name);
    } else if constexpr (std::is_same_v<M, LobbyStatus>) {
        io.list(message.names, kMostNames);
        io(message.network);
        io(message.engine);
        io(message.slot);
        io(message.countdown);
    } else if constexpr (std::is_same_v<M, Start>) {
        io(message.game);
        io(message.players);
        io(message.delay);
        io(message.slot);
        io(message.cheat);
        io.list(message.names, kMostNames);
    } else if constexpr (std::is_same_v<M, Bundle>) {
        io.list(message.parts, kMostParts);  // (each its length, then its bytes)
    } else if constexpr (std::is_same_v<M, Decided>) {
        io(message.game);
        io(message.until);
        io.list(message.presence, kMostPresence);
    } else if constexpr (std::is_same_v<M, Joining>) {
        io(message.game);
        io(message.player);
        io(message.step);
        io(message.arrives);
        io(message.delay);
        io.list(message.names, kMostNames);
        io(message.state);
        io.list(message.presence, kMostPresence);
    } else if constexpr (std::is_same_v<M, Inputs>) {
        io(message.game);
        io(message.player);
        io(message.first);
        io.list(message.inputs, kMostInputs);
    } else if constexpr (std::is_same_v<M, Quit> || std::is_same_v<M, Back>) {
        // nothing more
    }
}

}  // namespace

std::vector<std::uint8_t> encode(const Message& message) {
    std::vector<std::uint8_t> bytes;
    Out out{bytes};
    out(static_cast<std::uint8_t>(message.index()));
    if (message.index() == 0) {
        out(kMagic);  // (a Hello begins with it, after its kind: what isn't this game's is told apart)
    }
    std::visit(
        [&out](const auto& one) {
            auto copy = one;  // (fields takes what it reads into, too)
            fields(out, copy);
        },
        message);
    return bytes;
}

namespace {

template <std::size_t Index>
std::optional<Message> read_one(In& in) {
    using M = std::variant_alternative_t<Index, Message>;
    M message;
    fields(in, message);
    if constexpr (std::is_same_v<M, Bundle>) {
        if (std::ranges::any_of(message.parts, [](const auto& part) { return part.size() > kMostPart; })) {
            return std::nullopt;
        }
    }
    if (!in.done()) {
        return std::nullopt;
    }
    return Message{message};
}

template <std::size_t... Index>
std::optional<Message> read_kind(In& in, std::size_t kind, std::index_sequence<Index...> /*all*/) {
    std::optional<Message> read;
    (void)((kind == Index ? (read = read_one<Index>(in), true) : false) || ...);
    return read;
}

}  // namespace

std::vector<Message> unbundled(const Message& message) {
    const auto* bundle = std::get_if<Bundle>(&message);
    if (bundle == nullptr) {
        return {message};
    }
    std::vector<Message> messages;
    for (const std::vector<std::uint8_t>& part : bundle->parts) {
        if (std::optional<Message> one = decode(part); one && !std::holds_alternative<Bundle>(*one)) {
            messages.push_back(std::move(*one));
        }
    }
    return messages;
}

std::optional<Message> decode(std::span<const std::uint8_t> bytes) {
    In in{bytes};
    std::uint8_t kind = 0;
    in(kind);
    if (!in.ok() || kind >= std::variant_size_v<Message>) {
        return std::nullopt;
    }
    if (kind == 0) {
        std::uint32_t magic = 0;
        in(magic);
        if (magic != kMagic) {
            return std::nullopt;
        }
    }
    return read_kind(in, kind, std::make_index_sequence<std::variant_size_v<Message>>{});
}

std::string shown_name(std::string_view name, int player) {
    std::string shown;
    for (const char character : name) {
        const char upper = character >= 'a' && character <= 'z' ? static_cast<char>(character - 'a' + 'A') : character;
        const bool letter = upper >= 'A' && upper <= 'Z';
        const bool digit = upper >= '0' && upper <= '9';
        if ((letter || digit || upper == ' ') && shown.size() < kMostName) {
            shown.push_back(upper);
        }
    }
    while (!shown.empty() && shown.back() == ' ') {
        shown.pop_back();
    }
    if (shown.empty()) {
        shown = std::format("PLAYER {}", player + 1);
    }
    return shown;
}

}  // namespace lvr::net
