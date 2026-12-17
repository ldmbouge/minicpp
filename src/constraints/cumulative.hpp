#pragma once

#include "core/intvar.hpp"
#include "core/varitf.hpp"

// References:
// - Constraint-Based Scheduling (ISBN: 978-1-4615-1479-4)
// - A New Characterization of Relevant Intervals for Energetic Reasoning (DOI: 10.1007/978-3-319-10428-7_22)

/**
 * @brief Cumulative resource: at any time, the tasks in progress use at most the capacity.
 * @gccat{cumulative}
 */
class Cumulative : public Constraint {
public:
    static constexpr int IntervalsPerActivityPair = 12;

    struct TimeInterval {
        int start;
        int end;
    };

    struct Activity {
        int est;
        int lst;
        int p;
        int h;
    };

    // Energetic Reasoning on acts, whose first nbChanged activities are the ones that changed.
    // loads are the activities with p > 0 and h > 0: the only ones with energy, and to filter.
    // newMin and newMax are indexed like loads. Returns false when the resource is overused.
    static bool energeticReasoning(Activity const* acts, int n, int nbChanged,
                                   Activity const* loads, int nbLoads, int c,
                                   int* newMin, int* newMax);

    struct Domain {
        bool changed;
        int min;
        int max;
    };

private :
    int const _n;
    std::vector<var<int>::Ptr> _x;
    std::vector<int> const _p;
    std::vector<int> const _h;
    int const _c;
    std::vector<int> _l; // activities with p > 0 and h > 0
    std::vector<Activity> _acts; // the ones that changed first
    std::vector<Activity> _loads;
    std::vector<int> _newMin;
    std::vector<int> _newMax;

public:
    template<typename Vars>
    Cumulative(Vars& x, std::vector<int> const& p, std::vector<int> const& h, int c)
        : Constraint(x[0]->getSolver()), _n(x.size()), _x(x.begin(), x.end()), _p(p), _h(h), _c(c), _acts(_n)
    {
        assert(p.size() == x.size());
        assert(h.size() == x.size());
        for (int i = 0; i < _n; i += 1) {
            if (_p[i] > 0 and _h[i] > 0)
                _l.push_back(i);
        }
        _loads.resize(_l.size());
        _newMin.resize(_l.size());
        _newMax.resize(_l.size());
        setPriority(CLOW);
    }
    void post() override;
    void propagate() override;
};