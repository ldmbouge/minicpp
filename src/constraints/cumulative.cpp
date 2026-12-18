#include <algorithm>
#include "cumulative.hpp"

void Cumulative::post() {
  for (auto const & v : _x)
    v->propagateOnBoundChange(this);
}

bool Cumulative::energeticReasoning(Activity const* acts, int n, int nbChanged,
                                    Activity const* loads, int nbLoads, int c,
                                    int* newMin, int* newMax)
{
    using std::max;
    using std::min;
    for (int i = 0; i < n; i += 1) {
        int const esti = acts[i].est;
        int const lsti = acts[i].lst;
        int const lcti = lsti + acts[i].p;
        int const jEnd = i < nbChanged ? n : nbChanged;
        for (int j = 0; j < jEnd; j += 1) {
            int const estj = acts[j].est;
            int const ectj = estj + acts[j].p;
            int const lctj = acts[j].lst + acts[j].p;
            // The candidate intervals are built from the starts of i and the ends of j. A fixed
            // activity has one start (or end) instead of two, and its pairs give fewer intervals.
            int const starts[2] = {esti, lsti};
            int const nbStarts = esti == lsti ? 1 : 2;
            int const ends[2] = {ectj, lctj};
            int const nbEnds = ectj == lctj ? 1 : 2;
            TimeInterval intervals[IntervalsPerActivityPair];
            int nbIntervals = 0;
            auto add = [&](int t1, int t2) {
                if (t1 < t2) {
                    intervals[nbIntervals] = {t1, t2};
                    nbIntervals += 1;
                }
            };
            // Case 1
            for (int a = 0; a < nbStarts; a += 1) {
                for (int b = 0; b < nbEnds; b += 1)
                    add(starts[a], ends[b]);
            }
            // Case 2
            for (int a = 0; a < nbStarts; a += 1) {
                for (int b = 0; b < nbStarts; b += 1)
                    add(starts[a], estj + lctj - starts[b]);
            }
            // Case 3
            for (int a = 0; a < nbEnds; a += 1) {
                for (int b = 0; b < nbEnds; b += 1)
                    add(esti + lcti - ends[a], ends[b]);
            }
            for (int q = 0; q < nbIntervals; q += 1) {
                int const t1 = intervals[q].start;
                int const t2 = intervals[q].end;
                int w = 0;
                int maxGap = 0;
                for (int k = 0; k < nbLoads; k += 1) {
                    Activity const a = loads[k];
                    int const ls = max(0, min(a.est + a.p, t2) - max(a.est, t1));
                    int const rs = max(0, min(a.lst + a.p, t2) - max(a.lst, t1));
                    int const mi = min(ls, rs);
                    w += a.h * mi;
                    maxGap = max(maxGap, a.h * (max(ls, rs) - mi));
                }
                int const slack = c * (t2 - t1) - w;
                if (slack < 0)
                    return false;
                // An activity is filtered only if slack < h * (max(ls, rs) - min(ls, rs)).
                if (slack >= maxGap)
                    continue;
                for (int k = 0; k < nbLoads; k += 1) {
                    Activity const a = loads[k];
                    int const ls = max(0, min(a.est + a.p, t2) - max(a.est, t1));
                    int const rs = max(0, min(a.lst + a.p, t2) - max(a.lst, t1));
                    int const avail = slack + a.h * min(ls, rs);
                    if (avail < a.h * ls)
                        newMin[k] = max(newMin[k], t2 - avail / a.h);
                    if (avail < a.h * rs)
                        newMax[k] = min(newMax[k], t1 + avail / a.h - a.p);
                }
            }
        }
    }
    return true;
}

void Cumulative::propagate() {
    int nbChanged = 0;
    for (int i = 0; i < _n; i += 1) {
        if (_x[i]->changed()) {
            _acts[nbChanged] = {_x[i]->min(), _x[i]->max(), _p[i], _h[i]};
            nbChanged += 1;
        }
    }
    int next = nbChanged;
    for (int i = 0; i < _n; i += 1) {
        if (not _x[i]->changed()) {
            _acts[next] = {_x[i]->min(), _x[i]->max(), _p[i], _h[i]};
            next += 1;
        }
    }
    int const nbLoads = static_cast<int>(_l.size());
    for (int k = 0; k < nbLoads; k += 1) {
        int const i = _l[k];
        _loads[k] = {_x[i]->min(), _x[i]->max(), _p[i], _h[i]};
        _newMin[k] = _loads[k].est;
        _newMax[k] = _loads[k].lst;
    }
    if (not energeticReasoning(_acts.data(), _n, nbChanged, _loads.data(), nbLoads, _c, _newMin.data(), _newMax.data()))
        failNow();
    for (int k = 0; k < nbLoads; k += 1)
        _x[_l[k]]->updateBounds(_newMin[k], _newMax[k]);
}
