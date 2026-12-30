#pragma once
#include <windows.h>
typedef struct EdgeSpan {
    LONG first, last;
} EdgeSpan;

/* Remove [lo,hi) from sorted disjoint half-open intervals. One cut can
 * add at most one interval, so callers reserve one slot per occluder. */
static inline int edge_cut(EdgeSpan *spans, int n, LONG lo, LONG hi)
{
    if (lo >= hi) return n;
    for (int i = 0; i < n;) {
        EdgeSpan s = spans[i];
        if (hi <= s.first) break;
        if (lo >= s.last) {
            ++i;
        } else if (lo <= s.first && hi >= s.last) {
            --n;
            memmove(spans + i, spans + i + 1, (size_t)(n - i) * sizeof(*spans));
        } else if (lo <= s.first) {
            spans[i].first = hi;
            break;
        } else if (hi >= s.last) {
            spans[i++].last = lo;
        } else {
            memmove(spans + i + 2, spans + i + 1, (size_t)(n - i - 1) * sizeof(*spans));
            spans[i].last = lo;
            spans[i + 1].first = hi;
            spans[i + 1].last = s.last;
            ++n;
            break;
        }
    }
    return n;
}
