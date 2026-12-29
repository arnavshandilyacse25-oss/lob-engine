#include <iostream>

#include "lob/order_book.hpp"
#include "lob/types.hpp"

int main() {
    std::cout << "LOB Engine - Phase 0 Scaffold\n"
              << "sizeof(OrderRequest) = " << sizeof(lob::OrderRequest) << " bytes\n"
              << "sizeof(Trade)        = " << sizeof(lob::Trade) << " bytes\n";
    return 0;
}
