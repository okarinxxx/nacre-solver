#ifndef NACRE_CBLS_TUNING_H
#define NACRE_CBLS_TUNING_H

#include <cstddef>

namespace nacre::cbls {

inline constexpr double kManyToOneStandardRedrawWeight = 1.0;

inline constexpr double kOneToOneStandardSwapWeight = 1.0;

inline constexpr double kOrderedStandardRelocateWeight = 0.40;
inline constexpr double kOrderedStandardSwapWeight = 0.40;
inline constexpr double kOrderedStandardOrOptWeight = 0.19;
inline constexpr double kOrderedStandardTwoOptWeight = 0.01;

inline constexpr double kOrderedRouteNnRelocateWeight = 0.20;
inline constexpr double kOrderedRouteNnTwoOptWeight = 0.20;
inline constexpr double kOrderedRouteNnSwapWeight = 0.10;
inline constexpr double kOrderedRouteNnOrOptWeight = 0.10;
inline constexpr double kOrderedRouteRelocateWeight = 0.20;
inline constexpr double kOrderedRouteSwapWeight = 0.10;
inline constexpr double kOrderedRouteOrOptWeight = 0.09;
inline constexpr double kOrderedRouteTwoOptWeight = 0.01;

inline constexpr double kOrderedScheduleAdjacentWeight = 0.50;
inline constexpr double kOrderedScheduleRelocateWeight = 0.26;
inline constexpr double kOrderedScheduleSwapWeight = 0.15;
inline constexpr double kOrderedScheduleOrOptWeight = 0.09;

inline constexpr double kPartitionSequenceStandardRelocateWeight = 0.24;
inline constexpr double kPartitionSequenceStandardSwapWeight = 0.24;
inline constexpr double kPartitionSequenceStandardOrOptWeight = 0.114;
inline constexpr double kPartitionSequenceStandardTwoOptWeight = 0.006;
inline constexpr double kPartitionSequenceStandardInsertWeight = 0.172;
/** @brief 経路間 Swap の標準配分。 */
inline constexpr double kPartitionSequenceStandardExchangeWeight = 0.172;
inline constexpr double kPartitionSequenceStandardMergeWeight = 0.04;
inline constexpr double kPartitionSequenceStandardSplitWeight = 0.008;
inline constexpr double kPartitionSequenceStandardDissolveWeight = 0.008;

inline constexpr double kPartitionSetStandardInsertWeight = 0.43;
inline constexpr double kPartitionSetStandardSwapWeight = 0.43;
inline constexpr double kPartitionSetStandardMergeWeight = 0.10;
inline constexpr double kPartitionSetStandardSplitWeight = 0.02;
inline constexpr double kPartitionSetStandardDissolveWeight = 0.02;

inline constexpr double kScalarStandardRedrawWeight = 1.0;

inline constexpr double kSetStandardMoveWeight = 1.0 / 3.0;

inline constexpr double kSlackStandardRpcWeight = 1.0;

inline constexpr std::size_t kOrOptDefaultMaxSegmentLen = 3;

inline constexpr std::size_t kOrOptDefaultMinSegmentLen = 2;

inline constexpr double kPartitionSequenceInsertDefaultEmptyTargetProb = 1.0;

inline constexpr double kPartitionSetInsertDefaultEmptyTargetProb = 1.0;

/** @brief 分割の配列の Rekey が行き先を空ブロックから引く確率の既定値。付け替えと交換を等しく選ぶ。 */
inline constexpr double kPartitionRekeyDefaultEmptyTargetDrawProb = 0.5;

inline constexpr std::size_t kRouteNearestNeighborDefaultCount = 10;

namespace detail {

inline constexpr std::size_t kAcceptRetryLimit = 16;

inline constexpr std::size_t kChoiceAttemptBudget = 64;

inline constexpr std::size_t kConsistencyCheckTrialLimit = 100;

inline constexpr std::size_t kDependencyConcentrationThreshold = 64;

inline constexpr std::size_t kNonMemberRejectionMinCount = 8;

inline constexpr std::size_t kRootMoveTrialLimit = 10000;

inline constexpr double kSaAutoCoolingCoefFallback = 0.99;

inline constexpr double kSaAutoCoolingCoefMax = 0.9999999;

inline constexpr double kSaAutoCoolingCoefMin = 0.9;

inline constexpr double kSaAutoEndTemperatureRatio = 1e-6;

inline constexpr std::size_t kTabuAdaptiveTenureMaxFactor = 3;

inline constexpr double kTabuTenureJitterRatio = 0.3;

inline constexpr double kTabuFrequencyNegligible = 1e-9;

inline constexpr std::size_t kTabuFrequencyMaxEntries = 1'000'000;

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_TUNING_H
