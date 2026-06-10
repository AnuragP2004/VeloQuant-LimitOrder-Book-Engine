#include <iostream>
#include <iomanip>
#include <sstream>
#include <map>
#include <list>
#include <vector>
#include <unordered_map>
#include <memory>
#include <functional>
#include <atomic>
#include <stdexcept>
#include <cassert>
#include <cmath>

namespace LOB
{

    using OrderId = uint64_t;
    using Price = int64_t;
    using Quantity = uint64_t;
    using Timestamp = uint64_t;

    enum class Side
    {
        BUY,
        SELL
    };
    enum class Status
    {
        OPEN,
        PARTIALLY_FILLED,
        FILLED,
        CANCELLED
    };
    enum class OrderType
    {
        LIMIT,
        MARKET,
        IOC,
        FOK
    };

    struct Trade
    {
        OrderId makerOrderId, takerOrderId;
        Price price;
        Quantity quantity;
    };

    inline std::string sideToStr(Side s) { return s == Side::BUY ? "BUY" : "SELL"; }
    inline std::string statusToStr(Status s)
    {
        switch (s)
        {
        case Status::OPEN:
            return "OPEN";
        case Status::PARTIALLY_FILLED:
            return "PARTIALLY_FILLED";
        case Status::FILLED:
            return "FILLED";
        case Status::CANCELLED:
            return "CANCELLED";
        default:
            return "UNKNOWN";
        }
    }

    class Order
    {
    public:
        Order(OrderId id, Side side, Price price, Quantity qty,
              OrderType type = OrderType::LIMIT, Timestamp ts = 0)
            : id_(id), side_(side), price_(price),
              originalQty_(qty), remainingQty_(qty),
              type_(type), status_(Status::OPEN), timestamp_(ts)
        {
            if (qty == 0)
                throw std::invalid_argument("Quantity must be > 0");
            if (type == OrderType::LIMIT && price <= 0)
                throw std::invalid_argument("Limit price must be > 0");
        }
        OrderId id() const noexcept { return id_; }
        Side side() const noexcept { return side_; }
        Price price() const noexcept { return price_; }
        Quantity originalQty() const noexcept { return originalQty_; }
        Quantity remainingQty() const noexcept { return remainingQty_; }
        Quantity filledQty() const noexcept { return originalQty_ - remainingQty_; }
        OrderType type() const noexcept { return type_; }
        Status status() const noexcept { return status_; }
        Timestamp timestamp() const noexcept { return timestamp_; }
        bool isBuy() const noexcept { return side_ == Side::BUY; }
        bool isSell() const noexcept { return side_ == Side::SELL; }
        bool isOpen() const noexcept { return status_ == Status::OPEN || status_ == Status::PARTIALLY_FILLED; }
        bool isFilled() const noexcept { return status_ == Status::FILLED; }
        bool isCancelled() const noexcept { return status_ == Status::CANCELLED; }
        void fill(Quantity qty)
        {
            if (qty == 0 || qty > remainingQty_)
                throw std::invalid_argument("Invalid fill qty");
            remainingQty_ -= qty;
            status_ = (remainingQty_ == 0) ? Status::FILLED : Status::PARTIALLY_FILLED;
        }
        void cancel()
        {
            if (!isOpen())
                throw std::logic_error("Cannot cancel non-open order");
            status_ = Status::CANCELLED;
        }

    private:
        OrderId id_;
        Side side_;
        Price price_;
        Quantity originalQty_, remainingQty_;
        OrderType type_;
        Status status_;
        Timestamp timestamp_;
    };

    class PriceLevel
    {
    public:
        using OrderPtr = std::shared_ptr<Order>;
        using OrderList = std::list<OrderPtr>;
        explicit PriceLevel(Price price) : price_(price), totalQty_(0) {}
        Price price() const noexcept { return price_; }
        Quantity totalQty() const noexcept { return totalQty_; }
        bool empty() const noexcept { return orders_.empty(); }
        const OrderList &orders() const noexcept { return orders_; }
        void add(OrderPtr order)
        {
            totalQty_ += order->remainingQty();
            orders_.push_back(std::move(order));
        }
        bool remove(OrderId id)
        {
            for (auto it = orders_.begin(); it != orders_.end(); ++it)
            {
                if ((*it)->id() == id)
                {
                    totalQty_ -= (*it)->remainingQty();
                    orders_.erase(it);
                    return true;
                }
            }
            return false;
        }
        void reduceQty(Quantity filled) { totalQty_ -= filled; }
        void pruneFilledOrders()
        {
            while (!orders_.empty() && orders_.front()->isFilled())
                orders_.pop_front();
        }

    private:
        Price price_;
        Quantity totalQty_;
        OrderList orders_;
    };

    template <typename Comp>
    class HalfBook
    {
    public:
        using OrderPtr = std::shared_ptr<Order>;
        using LevelMap = std::map<Price, PriceLevel, Comp>;
        void add(OrderPtr order)
        {
            auto it = levels_.find(order->price());
            if (it == levels_.end())
                it = levels_.emplace(order->price(), PriceLevel(order->price())).first;
            it->second.add(order);
            index_[order->id()] = order->price();
        }
        bool cancel(OrderId id)
        {
            auto idx = index_.find(id);
            if (idx == index_.end())
                return false;
            auto lvl = levels_.find(idx->second);
            if (lvl != levels_.end())
            {
                lvl->second.remove(id);
                if (lvl->second.empty())
                    levels_.erase(lvl);
            }
            index_.erase(idx);
            return true;
        }
        bool empty() const noexcept { return levels_.empty(); }

        bool bestPrice(Price &outPrice) const noexcept
        {
            if (levels_.empty())
                return false;
            outPrice = levels_.begin()->first;
            return true;
        }

        PriceLevel *bestLevel() noexcept
        {
            if (levels_.empty())
                return nullptr;
            return &levels_.begin()->second;
        }
        void removeLevelIfEmpty(Price p)
        {
            auto it = levels_.find(p);
            if (it != levels_.end() && it->second.empty())
                levels_.erase(it);
        }
        void unindex(OrderId id) { index_.erase(id); }
        const LevelMap &levels() const noexcept { return levels_; }

        std::vector<std::pair<Price, Quantity>> snapshot(size_t depth = 10) const
        {
            std::vector<std::pair<Price, Quantity>> out;
            size_t n = 0;
            // FIXED FOR C++11: Removed structured binding auto &[p, lvl]
            for (auto it = levels_.begin(); it != levels_.end(); ++it)
            {
                if (n++ >= depth)
                    break;
                out.push_back(std::make_pair(it->first, it->second.totalQty()));
            }
            return out;
        }

    private:
        LevelMap levels_;
        std::unordered_map<OrderId, Price> index_;
    };

    class OrderBook
    {
    public:
        using BidBook = HalfBook<std::greater<Price>>;
        using AskBook = HalfBook<std::less<Price>>;
        BidBook &bids() noexcept { return bids_; }
        AskBook &asks() noexcept { return asks_; }
        const BidBook &bids() const noexcept { return bids_; }
        const AskBook &asks() const noexcept { return asks_; }

        bool bestBid(Price &p) const noexcept { return bids_.bestPrice(p); }
        bool bestAsk(Price &p) const noexcept { return asks_.bestPrice(p); }

        bool spread(Price &outSpread) const noexcept
        {
            Price b, a;
            if (bestBid(b) && bestAsk(a))
            {
                outSpread = a - b;
                return true;
            }
            return false;
        }

    private:
        BidBook bids_;
        AskBook asks_;
    };

    struct EngineCallbacks
    {
        std::function<void(const Trade &)> onTrade;
        std::function<void(const Order &)> onAccepted;
        std::function<void(const Order &)> onFilled;
        std::function<void(const Order &)> onPartialFill;
        std::function<void(const Order &)> onCancelled;
        std::function<void(OrderId, const std::string &)> onReject;
    };

    class MatchingEngine
    {
    public:
        using OrderPtr = std::shared_ptr<Order>;
        explicit MatchingEngine(EngineCallbacks cbs = {}) : cbs_(std::move(cbs)) {}

        std::vector<Trade> submit(OrderPtr order)
        {
            if (!order)
                throw std::invalid_argument("Null order");
            allOrders_[order->id()] = order;
            fire(cbs_.onAccepted, *order);
            std::vector<Trade> trades;
            switch (order->type())
            {
            case OrderType::LIMIT:
                trades = processLimit(order);
                break;
            case OrderType::MARKET:
                trades = processMarket(order);
                break;
            case OrderType::IOC:
                trades = processIOC(order);
                break;
            case OrderType::FOK:
                trades = processFOK(order);
                break;
            default:
                reject(order->id(), "Unknown type");
                return {};
            }
            if (!order->isOpen())
            {
                allOrders_.erase(order->id());
            }
            return trades;
        }

        bool cancel(OrderId id)
        {
            auto it = allOrders_.find(id);
            if (it == allOrders_.end() || !it->second->isOpen())
                return false;
            bool ok = it->second->isBuy() ? book_.bids().cancel(id) : book_.asks().cancel(id);
            if (ok)
            {
                it->second->cancel();
                fire(cbs_.onCancelled, *it->second);
                allOrders_.erase(it);
            }
            return ok;
        }

        const OrderBook &book() const noexcept { return book_; }

    private:
        std::vector<Trade> processLimit(OrderPtr o)
        {
            auto t = match(o);
            if (o->isOpen())
            {
                if (o->isBuy())
                    book_.bids().add(o);
                else
                    book_.asks().add(o);
            }
            return t;
        }
        std::vector<Trade> processMarket(OrderPtr o)
        {
            auto t = match(o);
            if (o->isOpen())
            {
                o->cancel();
                fire(cbs_.onCancelled, *o);
            }
            return t;
        }
        std::vector<Trade> processIOC(OrderPtr o)
        {
            auto t = match(o);
            if (o->isOpen())
            {
                o->cancel();
                fire(cbs_.onCancelled, *o);
            }
            return t;
        }
        std::vector<Trade> processFOK(OrderPtr o)
        {
            if (!canFill(o))
            {
                reject(o->id(), "FOK cannot be fully filled");
                o->cancel();
                return {};
            }
            return match(o);
        }

        std::vector<Trade> match(OrderPtr taker)
        {
            std::vector<Trade> trades;
            while (taker->isOpen())
            {
                PriceLevel *level = taker->isBuy() ? book_.asks().bestLevel() : book_.bids().bestLevel();
                if (!level)
                    break;
                if (taker->type() == OrderType::LIMIT)
                {
                    bool crosses = taker->isBuy() ? taker->price() >= level->price() : taker->price() <= level->price();
                    if (!crosses)
                        break;
                }
                Price lp = level->price();
                level->pruneFilledOrders();
                while (!level->empty() && taker->isOpen())
                {
                    OrderPtr maker = level->orders().front();
                    Quantity qty = std::min(taker->remainingQty(), maker->remainingQty());
                    Price px = maker->price();
                    level->reduceQty(qty);
                    maker->fill(qty);
                    taker->fill(qty);
                    trades.push_back({maker->id(), taker->id(), px, qty});
                    fire(cbs_.onTrade, trades.back());
                    if (maker->isFilled())
                    {
                        fire(cbs_.onFilled, *maker);
                        if (taker->isBuy())
                            book_.asks().unindex(maker->id());
                        else
                            book_.bids().unindex(maker->id());
                        allOrders_.erase(maker->id());
                        level->pruneFilledOrders();
                    }
                    else
                    {
                        fire(cbs_.onPartialFill, *maker);
                    }
                    if (taker->isFilled())
                        fire(cbs_.onFilled, *taker);
                    else if (taker->filledQty() > 0 && taker->isOpen())
                        fire(cbs_.onPartialFill, *taker);
                }
                if (taker->isBuy())
                    book_.asks().removeLevelIfEmpty(lp);
                else
                    book_.bids().removeLevelIfEmpty(lp);
            }
            return trades;
        }

        // FIXED FOR C++11: Split generic lambda into explicit overloads for Map types
        template <typename MapType>
        bool checkLevels(const MapType &levels, Quantity needed, OrderType type, bool isBuy, Price orderPrice) const
        {
            for (auto it = levels.begin(); it != levels.end(); ++it)
            {
                Price p = it->first;
                const PriceLevel &lvl = it->second;
                if (type == OrderType::LIMIT)
                {
                    bool crosses = isBuy ? orderPrice >= p : orderPrice <= p;
                    if (!crosses)
                        break;
                }
                if (lvl.totalQty() >= needed)
                    return true;
                needed -= lvl.totalQty();
            }
            return needed == 0;
        }

        bool canFill(const OrderPtr &o) const
        {
            Quantity needed = o->remainingQty();
            if (o->isBuy())
            {
                return checkLevels(book_.asks().levels(), needed, o->type(), true, o->price());
            }
            else
            {
                return checkLevels(book_.bids().levels(), needed, o->type(), false, o->price());
            }
        }

        void reject(OrderId id, const std::string &r)
        {
            if (cbs_.onReject)
                cbs_.onReject(id, r);
        }
        template <typename Fn, typename Arg>
        void fire(const Fn &fn, const Arg &a)
        {
            if (fn)
                fn(a);
        }

        OrderBook book_;
        std::unordered_map<OrderId, OrderPtr> allOrders_;
        EngineCallbacks cbs_;
    };

    // ---- Utilities ----
    class IdGen
    {
    public:
        static OrderId next() noexcept
        {
            static std::atomic<OrderId> c{1};
            return c.fetch_add(1, std::memory_order_relaxed);
        }
    };

    std::string priceStr(Price p)
    {
        std::ostringstream ss;
        ss << (p / 100) << "." << std::setw(2) << std::setfill('0') << std::abs(p % 100);
        return ss.str();
    }

    void printBook(const OrderBook &book, size_t depth = 5)
    {
        std::cout << "\n+---------------------------+\n";
        auto asks = book.asks().snapshot(depth);
        for (auto it = asks.rbegin(); it != asks.rend(); ++it)
            std::cout << "| ASK " << std::setw(8) << priceStr(it->first)
                      << "  qty=" << std::setw(6) << it->second << " |\n";

        Price sp;
        if (book.spread(sp))
            std::cout << "|   spread: " << std::setw(8) << priceStr(sp) << "         |\n";
        else
            std::cout << "|      (no spread)          |\n";

        auto bids = book.bids().snapshot(depth);
        // FIXED FOR C++11: Removed auto &[p, q]
        for (auto it = bids.begin(); it != bids.end(); ++it)
        {
            std::cout << "| BID " << std::setw(8) << priceStr(it->first)
                      << "  qty=" << std::setw(6) << it->second << " |\n";
        }
        std::cout << "+---------------------------+\n";
    }

    EngineCallbacks makeCallbacks()
    {
        return {
            [](const Trade &t)
            { std::cout << "[TRADE]   maker=#" << t.makerOrderId << " taker=#" << t.takerOrderId << " price=" << priceStr(t.price) << " qty=" << t.quantity << "\n"; },
            [](const Order &o)
            { std::cout << "[ACCEPTED] #" << o.id() << " " << sideToStr(o.side()) << " " << o.remainingQty() << " @ " << priceStr(o.price()) << "\n"; },
            [](const Order &o)
            { std::cout << "[FILLED]   #" << o.id() << "\n"; },
            [](const Order &o)
            { std::cout << "[PARTIAL]  #" << o.id() << " remaining=" << o.remainingQty() << "\n"; },
            [](const Order &o)
            { std::cout << "[CANCEL]   #" << o.id() << "\n"; },
            [](OrderId id, const std::string &r)
            { std::cout << "[REJECT]   #" << id << " -> " << r << "\n"; }};
    }

    // FIXED FOR C++11: Added explicit trailing return types for helper functions
    std::shared_ptr<Order> mkLimit(Side s, Price p, Quantity q) { return std::make_shared<Order>(IdGen::next(), s, p, q, OrderType::LIMIT); }
    std::shared_ptr<Order> mkMarket(Side s, Quantity q) { return std::make_shared<Order>(IdGen::next(), s, 0, q, OrderType::MARKET); }
    std::shared_ptr<Order> mkIOC(Side s, Price p, Quantity q) { return std::make_shared<Order>(IdGen::next(), s, p, q, OrderType::IOC); }
    std::shared_ptr<Order> mkFOK(Side s, Price p, Quantity q) { return std::make_shared<Order>(IdGen::next(), s, p, q, OrderType::FOK); }

}

using namespace LOB;

void scenario1()
{
    std::cout << "\n===== Scenario 1: Basic Limit Match =====\n";
    MatchingEngine eng(makeCallbacks());
    eng.submit(mkLimit(Side::SELL, 10050, 100));
    eng.submit(mkLimit(Side::SELL, 10075, 200));
    eng.submit(mkLimit(Side::SELL, 10100, 150));
    eng.submit(mkLimit(Side::BUY, 9950, 300));
    eng.submit(mkLimit(Side::BUY, 9925, 50));
    printBook(eng.book());
    std::cout << "\n-- Aggressive BUY @$101.00 x250 --\n";
    eng.submit(mkLimit(Side::BUY, 10100, 250));
    printBook(eng.book());
}
void scenario2()
{
    std::cout << "\n===== Scenario 2: Market Order =====\n";
    MatchingEngine eng(makeCallbacks());
    eng.submit(mkLimit(Side::SELL, 10000, 50));
    eng.submit(mkLimit(Side::SELL, 10010, 80));
    eng.submit(mkLimit(Side::SELL, 10020, 60));
    printBook(eng.book());
    std::cout << "\n-- Market BUY x120 --\n";
    eng.submit(mkMarket(Side::BUY, 120));
    printBook(eng.book());
}
void scenario3()
{
    std::cout << "\n===== Scenario 3: IOC & FOK =====\n";
    MatchingEngine eng(makeCallbacks());
    eng.submit(mkLimit(Side::SELL, 10000, 100));
    std::cout << "\n-- IOC BUY 60 @$100.00 --\n";
    eng.submit(mkIOC(Side::BUY, 10000, 60));
    std::cout << "\n-- FOK BUY 80 @$100.00 (only 40 left -> REJECT) --\n";
    eng.submit(mkFOK(Side::BUY, 10000, 80));
    std::cout << "\n-- FOK BUY 40 @$100.00 (exact -> SUCCESS) --\n";
    eng.submit(mkFOK(Side::BUY, 10000, 40));
}
void scenario4()
{
    std::cout << "\n===== Scenario 4: Cancellation =====\n";
    MatchingEngine eng(makeCallbacks());
    auto o = mkLimit(Side::BUY, 9900, 500);
    OrderId oid = o->id();
    eng.submit(o);
    printBook(eng.book());
    std::cout << "\n-- Cancel #" << oid << " --\n";
    eng.cancel(oid);
    printBook(eng.book());
}
void scenario5()
{
    std::cout << "\n===== Scenario 5: FIFO Priority =====\n";
    MatchingEngine eng(makeCallbacks());
    eng.submit(mkLimit(Side::SELL, 10000, 30));
    eng.submit(mkLimit(Side::SELL, 10000, 30));
    eng.submit(mkLimit(Side::SELL, 10000, 30));
    std::cout << "\n-- BUY 50: fill seller1(30) + seller2 partial(20) --\n";
    eng.submit(mkLimit(Side::BUY, 10000, 50));
}

int main()
{
    scenario1();
    scenario2();
    scenario3();
    scenario4();
    scenario5();
    std::cout << "\nAll scenarios done.\n";
    return 0;
}