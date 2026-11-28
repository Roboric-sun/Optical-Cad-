#pragma once
#include "optics/model.hpp"
namespace optics::detail {
struct SearchCancelled {};
struct SearchRange { double lower, upper, step; };
struct BoundedSearch {
    std::vector<double> x;
    OptimizationResult result;
};
BoundedSearch boundedCoordinateSearch(std::vector<double> x, const std::vector<SearchRange>& ranges,
    size_t iterations, const std::function<double(const std::vector<double>&)>& score,
    const std::function<bool(size_t, size_t, double)>& progress);
void setVariable(SequentialSystem&, const OptimizationVariable&, double);
void validateMeritDomain(const SequentialSystem&, const OptimizationPlan&, bool changingGeometry = false);
OptimizationResult coordinateOptimize(SequentialSystem&, const Catalog&, const OptimizationPlan&,
    std::function<bool(size_t,size_t,double)>);
inline void refocus(SequentialSystem& s, const Catalog& c, const OptimizationPlan& p) {
    if (p.allFieldsFocus) autofocusAllFields(s,c,p.pupilGrid); else autofocus(s,c);
}
}
