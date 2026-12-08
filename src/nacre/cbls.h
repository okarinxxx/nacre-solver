#ifndef NACRE_CBLS_H
#define NACRE_CBLS_H

// 用途ごとに、最初に開くヘッダとそこで探す名前を挙げる。パスは src/nacre/cbls/ から。
//
// モデル・決定変数・制約・目的
//   `env.h` `Env`
//   `model.h` `Model` `AddDecisionVar` `AddDecisionVarArray` `AddConstr` `SetObjective` `Optimize`
// 決定変数の型と、その標準の近傍
//   スカラー `scalar_move.h` `AddScalarMoves`
//   割当 `assignment_move.h` `AddManyToOneAssignmentMoves` `AddOneToOneAssignmentMoves`
//   スラック `slack_move.h` `AddSlackMoves`
//   列 `sequence.h` `Sequence` `sequence_move.h` `AddSequenceMoves`
//   順列 `permutation.h` `Permutation` `permutation_move.h` `AddPermutationMoves`
//   集合 `set.h` `Set` `set_move.h` `AddSetMoves`
//   分割した列 `partition_sequence.h` `PartitionSequence` `partition_sequence_move.h` `AddPartitionSequenceMoves`
//   分割した集合 `partition_set.h` `PartitionSet` `partition_set_move.h` `AddPartitionSetMoves`
//   経路 `route.h` `TourDistance` `route_move.h` `StandardRouteOrderedMoves`
// 式と集約
//   `var_expr.h` `Cast` `Abs`
//   `aggregate.h` `Sum` `SumBy` `Max` `Min` `ArgMax`
//   `predicate.h` `CountIf`
//   `select.h` `Select`
//   `element.h` `Contains` `First`
//   `lookup.h` `FirstMatch`
//   `pairwise.h` `PairwiseSum` `model.h` `AddSymmetricConstArray`
//   `recurrence.h` `ForwardScheduling`
//   `mapping.h` `Inverse`
// 独自のノードと近傍
//   `model.h` `AddInvariant` `AddRepair` `AddMove`
//   `move_accept.h` `Accept`
//   利用者が定義する変数の型 `var_impl.h` `VarImpl`
// ソルバーとパラメータ
//   `simulated_annealing.h` `SimulatedAnnealing`
//   `tabu_search.h` `TabuSearch`
//   `solver_param_base.h` `SolverParamBase`
// オブザーバ
//   `progress_observer.h` `CsvProgressObserver` `CsvNodeStatsObserver`
//   `dump_observer.h` `ModelDefinitionDumpObserver`
//   `solve_observer.h` `SolveObserver`
// 正しさの確認
//   `model.h` `ConsistencyCheck` `GetInfeasibilityReport`
//   `infeasibility_report.h` `InfeasibilityReport`

#include "nacre/cbls/aggregate.h"
#include "nacre/cbls/assignment_move.h"
#include "nacre/cbls/assignment_move_rules.h"
#include "nacre/cbls/assignment_value.h"
#include "nacre/cbls/cell_ref_array.h"
#include "nacre/cbls/combine.h"
#include "nacre/cbls/decision_spec.h"
#include "nacre/cbls/definition.h"
#include "nacre/cbls/diff.h"
#include "nacre/cbls/dump_observer.h"
#include "nacre/cbls/dynamic_graph.h"
#include "nacre/cbls/element.h"
#include "nacre/cbls/env.h"
#include "nacre/cbls/env_settings.h"
#include "nacre/cbls/expr_leaf.h"
#include "nacre/cbls/infeasibility_report.h"
#include "nacre/cbls/input_descriptor.h"
#include "nacre/cbls/input_slot.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/label.h"
#include "nacre/cbls/logger_factory.h"
#include "nacre/cbls/lookup.h"
#include "nacre/cbls/mapping.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/model_definition.h"
#include "nacre/cbls/model_state.h"
#include "nacre/cbls/move_accept.h"
#include "nacre/cbls/move_spec.h"
#include "nacre/cbls/node.h"
#include "nacre/cbls/node_def_manager.h"
#include "nacre/cbls/node_handle.h"
#include "nacre/cbls/node_runtime_manager.h"
#include "nacre/cbls/objective.h"
#include "nacre/cbls/operation_manager.h"
#include "nacre/cbls/order_relations.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/ordered_move.h"
#include "nacre/cbls/ordered_op.h"
#include "nacre/cbls/pairwise.h"
#include "nacre/cbls/partition_sequence.h"
#include "nacre/cbls/partition_sequence_move.h"
#include "nacre/cbls/partition_sequence_move_rules.h"
#include "nacre/cbls/partition_set.h"
#include "nacre/cbls/partition_set_move.h"
#include "nacre/cbls/partition_set_move_rules.h"
#include "nacre/cbls/permutation.h"
#include "nacre/cbls/permutation_move.h"
#include "nacre/cbls/permutation_move_rules.h"
#include "nacre/cbls/predicate.h"
#include "nacre/cbls/progress_observer.h"
#include "nacre/cbls/propagation_frontier.h"
#include "nacre/cbls/recurrence.h"
#include "nacre/cbls/route.h"
#include "nacre/cbls/route_move.h"
#include "nacre/cbls/run_length.h"
#include "nacre/cbls/scalar_move.h"
#include "nacre/cbls/schedule_move.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/sequence_move.h"
#include "nacre/cbls/sequence_move_rules.h"
#include "nacre/cbls/sequence_op.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/set_move.h"
#include "nacre/cbls/set_move_rules.h"
#include "nacre/cbls/set_op.h"
#include "nacre/cbls/simulated_annealing.h"
#include "nacre/cbls/slack_move.h"
#include "nacre/cbls/solution.h"
#include "nacre/cbls/solve_metrics.h"
#include "nacre/cbls/solve_observer.h"
#include "nacre/cbls/solve_report_observer.h"
#include "nacre/cbls/solver_base.h"
#include "nacre/cbls/solver_param_base.h"
#include "nacre/cbls/subscription_manager.h"
#include "nacre/cbls/symmetric.h"
#include "nacre/cbls/tabu_search.h"
#include "nacre/cbls/trigger_list.h"
#include "nacre/cbls/tuning.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_adapter.h"
#include "nacre/cbls/var_array.h"
#include "nacre/cbls/var_array_fwd.h"
#include "nacre/cbls/var_def_manager.h"
#include "nacre/cbls/var_expr.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/cbls/var_runtime_manager.h"
#include "nacre/cbls/work.h"
#include "nacre/cbls/work_def_manager.h"
#include "nacre/cbls/work_handle.h"
#include "nacre/cbls/work_ref.h"
#include "nacre/cbls/work_runtime_manager.h"

#endif  // NACRE_CBLS_H
