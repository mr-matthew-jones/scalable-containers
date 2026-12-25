// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// The Sieve of Eratosthenes with an index_set.
//
// Write down every number from 2 to n. Take the smallest number still on the list: it is prime,
// so cross out all of its multiples. Repeat with the next number still on the list. Whatever is
// never crossed out is prime.
//
// An index_set is a natural fit. It holds one bit per number, so the list for n = 100 million
// takes about 12.7 MB. Crossing a number out is erase(), a single bit, and walking the list
// skips the crossed-out numbers 64 at a time. Best of all, an index_set iterator stays valid
// while the set changes, so we can walk the list and cross numbers out ahead of us in the same
// loop, exactly as you would on paper.
#include <mmj/containers/index_set.hpp>
#include <cstdint>
#include <cstdio>

using mmj::containers::index_set;

// Returns the primes up to and including n.
index_set sieve(std::uint32_t n) {
    index_set numbers(std::size_t(n) + 1);       // room for the indices 0..n
    for (std::uint32_t i = 2; i <= n; ++i)       // write down 2..n
        numbers.insert(i);

    for (std::uint32_t p : numbers) {            // the smallest number left is always prime
        if (std::uint64_t(p) * p > n)            // its smaller multiples are already crossed out,
            break;                               // so past sqrt(n) there is nothing left to do
        for (std::uint64_t m = std::uint64_t(p) * p; m <= n; m += p)
            numbers.erase(m);                    // cross out p*p, p*p + p, ...
    }                                            // ++ moves on to the next survivor
    return numbers;
}

int main() {
    const index_set primes = sieve(1'000'000);

    std::printf("%zu primes below one million\n", primes.size());

    std::printf("the first ten:");
    int shown = 0;
    for (std::uint32_t p : primes) {             // members come out in ascending order
        std::printf(" %u", p);
        if (++shown == 10) break;
    }
    std::printf("\nthe largest: %u\n", *primes.max());

    // A set answers questions directly: is 999,983 prime, and which prime comes next after 500,000?
    std::printf("999983 is %s\n", primes.contains(999'983) ? "prime" : "composite");
    std::printf("the first prime after 500000 is %u\n", *primes.lower_bound(500'001));

    // The known answer: there are 78,498 primes below one million. (This example is also a test.)
    if (primes.size() != 78'498) {
        std::printf("wrong: expected 78498 primes\n");
        return 1;
    }
    return 0;
}
