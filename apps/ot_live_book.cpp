#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <termios.h>
#include <unistd.h>
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>
#include "optitrade/live/coinbase_feed.hpp"

namespace {
using namespace optitrade::live;
using Clock = std::chrono::steady_clock;
volatile std::sig_atomic_t interrupted = 0;
void signal_handler(int) { interrupted = 1; }
std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
}

struct Options {
    std::string product = "BTC-USD", record, replay;
    unsigned depth = 10, refresh_ms = 100, duration = 0, max_levels = 250'000;
    bool json = false, color = true;
};
unsigned number(const std::string& text, unsigned lo, unsigned hi) {
    unsigned value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < lo || value > hi)
        throw std::runtime_error("Invalid numeric argument: " + text);
    return value;
}
void usage() {
    std::cout << "Usage: ot_live_book [options]\n"
        "  --product BTC-USD    Coinbase product (eight decimal places supported)\n"
        "  --depth 10           Display 1..30 levels per side (stores full depth)\n"
        "  --refresh-ms 100     Render every 50..5000 ms\n"
        "  --duration 30        Stop after seconds; 0 runs until q/Ctrl-C\n"
        "  --max-levels 250000  Maximum stored levels per side; overflow resyncs\n"
        "  --json              JSONL output (also automatic when stdout is redirected)\n"
        "  --no-color          Disable terminal colors\n"
        "  --record FILE       Record incoming public feed messages as JSONL\n"
        "  --replay FILE       Replay recorded messages, one every 50 ms; no network\n"
        "  --help              Show this help\n"
        "Terminal keys: q quit, r reconnect and request a fresh snapshot.\n";
}
Options options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto value = [&]() -> std::string {
            if (++i == argc) throw std::runtime_error("Missing value for " + arg);
            return argv[i];
        };
        if (arg == "--product") o.product = value();
        else if (arg == "--depth") o.depth = number(value(), 1, 30);
        else if (arg == "--refresh-ms") o.refresh_ms = number(value(), 50, 5000);
        else if (arg == "--duration") o.duration = number(value(), 0, 86400);
        else if (arg == "--max-levels") o.max_levels = number(value(), 1, 1'000'000);
        else if (arg == "--record") o.record = value();
        else if (arg == "--replay") o.replay = value();
        else if (arg == "--json") o.json = true;
        else if (arg == "--no-color") o.color = false;
        else throw std::runtime_error("Unknown option: " + arg);
    }
    if (o.product.empty() || o.product.size() > 32 ||
        o.product.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != std::string::npos)
        throw std::runtime_error("Product must be an uppercase Coinbase product such as BTC-USD");
    if (!o.replay.empty() && !o.record.empty()) throw std::runtime_error("Use --record with a live connection, or --replay alone");
    o.json = o.json || !isatty(STDOUT_FILENO);
    return o;
}

class Terminal {
public:
    explicit Terminal(bool active) : active_(active) {
        if (!active_) return;
        if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &original_) == 0) {
            auto raw = original_;
            raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
            raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
            input_ = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
        }
        std::cout << "\033[?1049h\033[?25l\033[2J" << std::flush;
    }
    ~Terminal() {
        if (input_) tcsetattr(STDIN_FILENO, TCSANOW, &original_);
        if (active_) std::cout << "\033[0m\033[?25h\033[?1049l" << std::flush;
    }
    char key() const {
        char c{};
        return input_ && read(STDIN_FILENO, &c, 1) == 1 ? c : '\0';
    }
private:
    bool active_, input_{false};
    termios original_{};
};

struct View {
    FeedPhase phase{};
    FeedStats stats;
    std::vector<DepthLevel> bids, asks;
    std::size_t bid_depth{}, ask_depth{};
    std::uint64_t age{}, elapsed{};
    std::string error, exchange_time;
    std::string digest;
};
View view(const CoinbaseFeed& feed, const Options& o, std::uint64_t start) {
    View v;
    v.phase = feed.phase(); v.stats = feed.stats();
    v.bids = feed.book().top(BookSide::bid, o.depth);
    v.asks = feed.book().top(BookSide::ask, o.depth);
    v.bid_depth = feed.book().depth(BookSide::bid); v.ask_depth = feed.book().depth(BookSide::ask);
    const auto now = now_ms();
    v.age = feed.last_book_ms() == 0 ? 0 : now - feed.last_book_ms();
    v.elapsed = now - start;
    v.error = feed.error(); v.exchange_time = feed.exchange_time();
    return v;
}
std::string safe_text(std::string text) {
    // Provider text must not inject terminal control sequences.
    for (char& c : text) if (static_cast<unsigned char>(c) < 32 || static_cast<unsigned char>(c) >= 127) c = '?';
    if (text.size() > 100) text.resize(100);
    return text;
}
nlohmann::json rows_json(const std::vector<DepthLevel>& rows) {
    auto out = nlohmann::json::array();
    for (const auto& row : rows) out.push_back({{"price", format_decimal(row.price)}, {"quantity", format_decimal(row.quantity)}});
    return out;
}
void render(const View& v, const Options& o, bool summary = false) {
    const double seconds = std::max(0.001, static_cast<double>(v.elapsed) / 1000.0);
    if (o.json) {
        nlohmann::json j = {{"event", summary ? "summary" : "book"}, {"source", o.replay.empty() ? "coinbase" : "replay"},
            {"product", o.product}, {"status", phase_name(v.phase)}, {"elapsed_ms", v.elapsed},
            {"age_ms", v.phase == FeedPhase::live ? nlohmann::json(v.age) : nlohmann::json(nullptr)},
            {"snapshots", v.stats.snapshots}, {"batches", v.stats.batches}, {"level_updates", v.stats.level_updates},
            {"messages", v.stats.messages}, {"heartbeats", v.stats.heartbeats}, {"connections", v.stats.connections},
            {"disconnects", v.stats.disconnects}, {"invalid_messages", v.stats.invalid_messages},
            {"ignored_before_snapshot", v.stats.ignored_before_snapshot}, {"bid_depth", v.bid_depth}, {"ask_depth", v.ask_depth},
            {"bids", rows_json(v.bids)}, {"asks", rows_json(v.asks)}, {"exchange_time", v.exchange_time}, {"error", v.error}};
        if (!v.bids.empty() && !v.asks.empty()) j["spread"] = format_decimal(v.asks.front().price - v.bids.front().price);
        if (summary) j["book_digest"] = v.digest;
        std::cout << j.dump() << '\n' << std::flush;
        return;
    }
    const char* green = o.color ? "\033[32m" : "", *red = o.color ? "\033[31m" : "", *reset = o.color ? "\033[0m" : "";
    std::ostringstream s;
    s << "\033[HOptiTrade | " << (o.replay.empty() ? "COINBASE PUBLIC" : "RECORDED REPLAY") << " | " << o.product
      << " | " << phase_name(v.phase) << "\033[K\n"
      << "Aggregated depth | 50 ms batches | q quit | r resync\033[K\n\033[K\n";
    if (!v.bids.empty() && !v.asks.empty()) {
        const auto bid = v.bids.front().price, ask = v.asks.front().price;
        s << "Spread " << format_decimal(ask - bid, 2) << "   Mid " << format_decimal(bid + (ask - bid) / 2, 2)
          << "   Last book received " << v.age << " ms ago\033[K\n";
    } else s << "Waiting for a fresh snapshot; no book published\033[K\n";
    s << "Stored depth: " << v.bid_depth << " bids / " << v.ask_depth << " asks (showing " << o.depth << ")\033[K\n"
      << "           BID QTY          BID PRICE |          ASK PRICE            ASK QTY\033[K\n";
    for (unsigned i = 0; i < o.depth; ++i) {
        s << green;
        if (i < v.bids.size()) s << std::setw(18) << format_decimal(v.bids[i].quantity, 8) << std::setw(19) << format_decimal(v.bids[i].price, 2);
        else s << std::string(37, ' ');
        s << reset << " | " << red;
        if (i < v.asks.size()) s << std::setw(18) << format_decimal(v.asks[i].price, 2) << std::setw(19) << format_decimal(v.asks[i].quantity, 8);
        s << reset << "\033[K\n";
    }
    s << "\033[K\nSnapshots " << v.stats.snapshots << " | Batches " << v.stats.batches << " | Level changes " << v.stats.level_updates
      << " | Heartbeats " << v.stats.heartbeats << "\033[K\n"
      << std::fixed << std::setprecision(1) << "Average " << static_cast<double>(v.stats.batches) / seconds << " batches/s | "
      << static_cast<double>(v.stats.level_updates) / seconds << " changes/s | Connections " << v.stats.connections
      << " | Invalid " << v.stats.invalid_messages << "\033[K\n"
      << "Exchange time: " << safe_text(v.exchange_time) << "\033[K\n"
      << safe_text(v.error) << "\033[K\n"
      << "Receive age uses a local monotonic clock; it is not exchange-to-client latency.\033[K\n\033[J";
    std::cout << s.str() << std::flush;
}

int run(const Options& o) {
    std::ofstream record;
    std::ifstream replay;
    if (!o.record.empty()) {
        record.open(o.record, std::ios::out | std::ios::app);
        if (!record) throw std::runtime_error("Cannot open recording: " + o.record);
        // Append permits a later session's snapshot to restart a recording.
    }
    if (!o.replay.empty()) {
        replay.open(o.replay);
        if (!replay) throw std::runtime_error("Cannot open replay: " + o.replay);
    }
    CoinbaseFeed feed(o.product, o.max_levels);
    std::mutex mutex;
    std::atomic<bool> resync{false}, fatal{false}, shutting_down{false};
    std::string io_error;
    const auto subscription = nlohmann::json({{"type", "subscribe"}, {"product_ids", {o.product}},
        {"channels", {"level2_batch", "heartbeat"}}}).dump();
    ix::WebSocket socket;
    socket.setUrl("wss://ws-feed.exchange.coinbase.com");
    socket.disablePerMessageDeflate();
    socket.setPingInterval(30);
    socket.setMinWaitBetweenReconnectionRetries(1000);
    socket.setMaxWaitBetweenReconnectionRetries(30'000);
    socket.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        std::lock_guard lock(mutex);
        if (shutting_down && msg->type != ix::WebSocketMessageType::Message) return;
        if (msg->type == ix::WebSocketMessageType::Open) {
            feed.connected(now_ms());
            if (!socket.sendText(subscription).success) {
                feed.disconnected("Could not send subscription");
                resync = true;
            }
        } else if (msg->type == ix::WebSocketMessageType::Close) {
            feed.disconnected("Socket closed; reconnecting");
        } else if (msg->type == ix::WebSocketMessageType::Error) {
            feed.disconnected(msg->errorInfo.reason);
        } else if (msg->type == ix::WebSocketMessageType::Message) {
            if (record.is_open() && msg->str.size() <= CoinbaseFeed::kMaxMessageBytes) {
                // JSON whitespace can contain literal newlines outside strings.
                // Fold those to spaces so each incoming frame occupies one line.
                for (char c : msg->str) record.put(c == '\n' || c == '\r' ? ' ' : c);
                record.put('\n');
                record.flush();
                if (!record) { io_error = "Recording write failed"; fatal = true; }
            }
            const auto result = feed.consume(msg->str, now_ms());
            if (result == FeedOutcome::resync) resync = true;
            if (result == FeedOutcome::fatal) fatal = true;
        }
    });
    Terminal terminal(!o.json);
    const auto start = now_ms();
    auto next_render = start, next_replay = start, next_restart = start;
    if (replay.is_open()) feed.connected(start);
    else socket.start();
    bool eof = false;
    while (!interrupted && !fatal && !eof) {
        const auto now = now_ms();
        if (o.duration && now - start >= static_cast<std::uint64_t>(o.duration) * 1000) break;
        const char key = terminal.key();
        if (key == 'q' || key == 'Q') break;
        if (key == 'r' || key == 'R') resync = true;
        if (replay.is_open() && now >= next_replay) {
            // Bound each JSONL record before parsing, including untrusted replay files.
            std::string line;
            char c{};
            while (replay.get(c) && c != '\n') {
                if (line.size() >= CoinbaseFeed::kMaxMessageBytes) throw std::runtime_error("Replay line exceeds 32 MiB");
                line.push_back(c);
            }
            if (line.empty() && !replay) eof = true;
            else {
                std::lock_guard lock(mutex);
                const auto result = feed.consume(line, now);
                if (result == FeedOutcome::resync || result == FeedOutcome::fatal) fatal = true;
            }
            next_replay = now + 50;
        }
        {
            std::lock_guard lock(mutex);
            if (feed.stale(now)) { feed.disconnected("Feed stale; requesting a fresh snapshot"); resync = true; }
        }
        if (resync && !replay.is_open() && now >= next_restart) {
            // stop() joins the network thread, so it must run outside its callback and mutex.
            std::string reason;
            { std::lock_guard lock(mutex); reason = feed.error(); }
            if (reason.empty()) reason = "Manual resync; requesting a fresh snapshot";
            socket.stop();
            { std::lock_guard lock(mutex); feed.disconnected(std::move(reason)); }
            resync = false;
            socket.start();
            next_restart = now + 2000;
        }
        if (now >= next_render) {
            View v;
            { std::lock_guard lock(mutex); v = view(feed, o, start); }
            render(v, o);
            next_render = now + o.refresh_ms;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    // Join ingestion before taking the final view: every recorded update must
    // be represented in the summary. Intentional shutdown events keep the last
    // observed market state; genuine disconnects during the session clear it.
    shutting_down = true;
    socket.stop();
    View final;
    {
        std::lock_guard lock(mutex);
        final = view(feed, o, start);
        std::ostringstream digest;
        digest << std::hex << std::setfill('0') << std::setw(16) << feed.book().digest();
        final.digest = digest.str();
        feed.stop();
    }
    render(final, o, true); // Summary describes the last observed state, before shutdown.
    if (!io_error.empty()) std::cerr << io_error << '\n';
    const bool success = !fatal && final.phase == FeedPhase::live && final.stats.snapshots > 0 && final.stats.batches > 0;
    if (!success && o.json) std::cerr << "No healthy snapshot + update session completed. " << safe_text(final.error) << '\n';
    return success ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) if (std::string_view(argv[i]) == "--help") { usage(); return 0; }
    try {
        const auto o = options(argc, argv);
        std::signal(SIGINT, signal_handler);
        std::signal(SIGTERM, signal_handler);
        std::signal(SIGPIPE, SIG_IGN);
        ix::initNetSystem();
        const int result = run(o);
        ix::uninitNetSystem();
        return result;
    } catch (const std::exception& e) {
        std::cerr << "ot_live_book: " << e.what() << '\n';
        return 2;
    }
}
