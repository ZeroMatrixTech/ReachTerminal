#include "api.hpp"
#include "widgets.hpp"
#include <iostream>
int main() {
    int count = 0;
    auto check = [&](bool v) {
        if (!v)
            throw std::runtime_error("Native adapter assertion failed");
        ++count;
    };
    check(std::abs(plotNumber("123.456") - 123.456) < 1e-10);
    check(plotNumber(0) == 0);
    check(std::isnan(plotNumber(nullptr)));
    check(std::isnan(plotNumber("12bad")));
    check(std::isnan(plotNumber("nan")));
    check(std::isnan(plotNumber("inf")));
    check(std::isnan(plotNumber("1,2")));
    Plot plot;
    plot.dates = {"2024-02-28", "2024-03-01", "2024-03-19"};
    plot.calendarAxis();
    check(plot.widestGap == 18 && std::abs(plot.position(1) - .1) < 1e-8);
    check(plot.nearest(.22) == 1 && plot.nearest(.8) == 2 && plot.nearest(-.1) == 0);
    plot.dates[1] = plot.dates[0];
    plot.calendarAxis();
    check(plot.offsets.empty() && plot.position(1) == .5 && plot.nearest(.45) == 1);
    check(quantityText(0.000001) == "0.000001" && quantityText(201.25) == "201.25");
    check(percent(.05) == "5.00%" && percent(nullptr) == "—");
    auto cells = hedgeCells({{"id", "P"},
                             {"type", "OPT"},
                             {"underlying", "MODEL"},
                             {"spot", .12345},
                             {"quantity", .000001},
                             {"multiplier", 100},
                             {"right", "put"},
                             {"strike", .11999},
                             {"years", .00125},
                             {"volatility", .213456},
                             {"rate", .02345},
                             {"yield", .00002}});
    check(inputNumber(cells[4]) == .000001 && inputNumber(cells[8]) == .00125);
    check(std::abs(inputNumber(cells[9]) / 100 - .213456) < 1e-12 &&
          inputNumber(cells[11]) == .002);
    check(LocalApi::encode("Apple & AAPL") == "Apple%20%26%20AAPL");
    check(LocalApi::encode("../orders?x=1") == "..%2Forders%3Fx%3D1");
    std::atomic<bool> stop = false;
    bool rejected = false;
    try {
        LocalApi invalid(0, "user", stop);
    } catch (...) {
        rejected = true;
    }
    check(rejected);
    std::cout << count << " native data-adapter assertions passed\n";
}
