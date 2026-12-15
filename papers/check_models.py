"""Exhaustive small cases for Sections 11 and 12, independent of the C++ runtime."""
from itertools import product


def replay(trace):
    high = mask = 0
    accepted = set()
    for seq, authentic in trace:
        age = high - seq
        admit = authentic and (age < 0 or (age < 64 and not mask & (1 << age)))
        assert admit == (authentic and seq not in accepted and seq > high - 64)
        if admit:
            accepted.add(seq)
            if age < 0:
                mask = 0 if -age >= 64 else (mask << -age) % (1 << 64)
                high = seq
            mask |= 1 << (high - seq)
        assert high == max(accepted, default=0)
        assert mask == sum(1 << (high - s) for s in accepted if high - s < 64)


def partitions(weights, limit, budget):
    # Dynamic programming finds the fewest records for every prefix.
    best = [0]
    count = used = members = 0
    for end, weight in enumerate(weights, 1):
        if members == limit or used + weight > budget:
            members = used = 0
        if not members:
            count += 1
        members += 1
        used += weight
        best.append(1 + min(best[i] for i in range(max(0, end-limit), end)
                            if sum(weights[i:end]) <= budget))
        assert best[end] == count


def losses(sizes):
    # At p=1/2 each binary pattern has equal weight. Use exact integer moments.
    n = sum(sizes)
    totals = [sum(k*b for k, b in zip(sizes, bits))
              for bits in product((0, 1), repeat=len(sizes))]
    assert 2 * sum(totals) == n * len(totals)
    assert sum((2*x-n)**2 for x in totals) == len(totals) * sum(k*k for k in sizes)


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O so assertions are enabled")
    events = list(product((0, 1, 63, 64, 65, 128), (True, False)))
    for trace in product(events, repeat=4):
        replay(trace)
    for weights in product(range(1, 6), repeat=6):
        for limit in range(1, 5):
            partitions(weights, limit, 5)
    for sizes in product(range(1, 5), repeat=4):
        losses(sizes)
    print("Passed 20,736 replay traces, 62,500 packing cases and 256 loss profiles.")
