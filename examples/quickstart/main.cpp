#include "Config/ConfigStore.h"

#include <iostream>

int main()
{
    LSX_LIB::Config::ConfigStore config;
    const auto loaded = config.loadFromString("[sensor]\nsample_rate_hz = 1000\n");
    if (loaded.isErr()) {
        std::cerr << "Invalid INI: " << loaded.error() << '\n';
        return 1;
    }

    // A missing or invalid key returns the fallback, not the expected value.
    const auto rate = config.getInt("sensor", "sample_rate_hz", -1);
    if (rate != 1000) {
        std::cerr << "Expected 1000 Hz, got " << rate << '\n';
        return 2;
    }

    std::cout << "sample_rate_hz=" << rate << '\n';
    return 0;
}
