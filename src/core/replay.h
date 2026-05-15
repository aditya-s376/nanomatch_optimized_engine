#pragma once

#include "core/book_concept.h"
#include "core/types.h"

namespace nm {
template <OrderBookLike Book, class Sink>
inline void apply(Book& book, const OrderEvent& x, Sink& sink) {
    switch (x.type) {
        case EventType::Add: book.submit({x.id, x.price, x.qty, x.side, OrderType::Limit}, sink); break;
        case EventType::Market: book.submit({x.id, x.price, x.qty, x.side, OrderType::Market},sink); break;
        case EventType::Cancel: book.cancel(x.id); break;
        case EventType::End: break;
    }
}
}  // namespace nm
