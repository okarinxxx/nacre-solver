#ifndef RADEN_CBLS_H
#define RADEN_CBLS_H

// 用途ごとに、最初に開くヘッダとそこで探す名前を挙げる。パスは src/raden/cbls/ から。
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

#include "raden/cbls/aggregate.h"
#include "raden/cbls/assignment_move.h"
#include "raden/cbls/assignment_move_rules.h"
#include "raden/cbls/assignment_value.h"
#include "raden/cbls/cell_ref_array.h"
#include "raden/cbls/combine.h"
#include "raden/cbls/decision_spec.h"
#include "raden/cbls/definition.h"
#include "raden/cbls/diff.h"
#include "raden/cbls/dump_observer.h"
#include "raden/cbls/dynamic_graph.h"
#include "raden/cbls/element.h"
#include "raden/cbls/env.h"
#include "raden/cbls/env_settings.h"
#include "raden/cbls/expr_leaf.h"
#include "raden/cbls/infeasibility_report.h"
#include "raden/cbls/input_descriptor.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/label.h"
#include "raden/cbls/logger_factory.h"
#include "raden/cbls/lookup.h"
#include "raden/cbls/mapping.h"
#include "raden/cbls/membership_op.h"
#include "raden/cbls/model.h"
#include "raden/cbls/model_definition.h"
#include "raden/cbls/model_state.h"
#include "raden/cbls/move_accept.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/node.h"
#include "raden/cbls/node_def_manager.h"
#include "raden/cbls/node_handle.h"
#include "raden/cbls/node_runtime_manager.h"
#include "raden/cbls/objective.h"
#include "raden/cbls/operation_manager.h"
#include "raden/cbls/order_relations.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/ordered_move.h"
#include "raden/cbls/ordered_op.h"
#include "raden/cbls/pairwise.h"
#include "raden/cbls/partition_sequence.h"
#include "raden/cbls/partition_sequence_move.h"
#include "raden/cbls/partition_sequence_move_rules.h"
#include "raden/cbls/partition_set.h"
#include "raden/cbls/partition_set_move.h"
#include "raden/cbls/partition_set_move_rules.h"
#include "raden/cbls/permutation.h"
#include "raden/cbls/permutation_move.h"
#include "raden/cbls/permutation_move_rules.h"
#include "raden/cbls/predicate.h"
#include "raden/cbls/progress_observer.h"
#include "raden/cbls/propagation_frontier.h"
#include "raden/cbls/recurrence.h"
#include "raden/cbls/route.h"
#include "raden/cbls/route_move.h"
#include "raden/cbls/run_length.h"
#include "raden/cbls/scalar_move.h"
#include "raden/cbls/schedule_move.h"
#include "raden/cbls/select.h"
#include "raden/cbls/sequence.h"
#include "raden/cbls/sequence_move.h"
#include "raden/cbls/sequence_move_rules.h"
#include "raden/cbls/sequence_op.h"
#include "raden/cbls/set.h"
#include "raden/cbls/set_move.h"
#include "raden/cbls/set_move_rules.h"
#include "raden/cbls/set_op.h"
#include "raden/cbls/simulated_annealing.h"
#include "raden/cbls/slack_move.h"
#include "raden/cbls/solution.h"
#include "raden/cbls/solve_metrics.h"
#include "raden/cbls/solve_observer.h"
#include "raden/cbls/solve_report_observer.h"
#include "raden/cbls/solver_base.h"
#include "raden/cbls/solver_param_base.h"
#include "raden/cbls/subscription_manager.h"
#include "raden/cbls/symmetric.h"
#include "raden/cbls/tabu_search.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_adapter.h"
#include "raden/cbls/var_array.h"
#include "raden/cbls/var_array_fwd.h"
#include "raden/cbls/var_def_manager.h"
#include "raden/cbls/var_expr.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_ref.h"
#include "raden/cbls/var_runtime_manager.h"
#include "raden/cbls/work.h"
#include "raden/cbls/work_def_manager.h"
#include "raden/cbls/work_handle.h"
#include "raden/cbls/work_ref.h"
#include "raden/cbls/work_runtime_manager.h"

#endif  // RADEN_CBLS_H
