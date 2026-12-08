# モデル定義 (自動出力)

## 概要

| 項目 | 値 |
|---|---|
| 変数 | 53 |
| ノード | 8 |
| 辺 | 10 |

### キー空間

| キー型 | 要素数 |
|---|---|
| OperationTag | 36 |
| MachineTag | 6 |

## 定数

| 名前 | 説明 |
|---|---|
| machine | machine each operation needs |
| duration | processing time |

## 決定変数

| 名前 | 添字 | 値の型 | 要素数 | 初期値 | 説明 |
|---|---|---|---|---|---|
| operation_order | - | Permutation<OperationTag> | 1 | [0][1][2][3][4][5][6][7][8][9][10][11][12][13][14][15][16][17][18][19][20][21][22][23][24][25][26][27][28][29][30][31][32][33][34][35] |  |

## 派生変数

| 名前 | 添字 | 値の型 | 要素数 | 生産者 | 説明 |
|---|---|---|---|---|---|
| ordered_inverse | [MachineTag] | Sequence<OperationTag> | 6 | ordered_inverse(operation_order) |  |
| span | [OperationTag] | Interval<int64> | 36 | forward_scheduling(operation_order) | [start, end) of each operation |
| forward_scheduling_chains[0][0] | - | Sequence<OperationTag> | 1 | forward_scheduling(operation_order) |  |
| forward_scheduling_chains[0][1] | - | Sequence<OperationTag> | 1 | forward_scheduling(operation_order) |  |
| forward_scheduling_chains[0][2] | - | Sequence<OperationTag> | 1 | forward_scheduling(operation_order) |  |
| forward_scheduling_chains[0][3] | - | Sequence<OperationTag> | 1 | forward_scheduling(operation_order) |  |
| forward_scheduling_chains[0][4] | - | Sequence<OperationTag> | 1 | forward_scheduling(operation_order) |  |
| forward_scheduling_chains[0][5] | - | Sequence<OperationTag> | 1 | forward_scheduling(operation_order) |  |
| forward_scheduling[0]_graph | - | DynamicGraph<OperationTag> | 1 | forward_scheduling(operation_order) |  |
| makespan | - | int64 | 1 | max(span) | end of the last operation |
| argmax | - | OperationTag | 1 | max(span) |  |
| expr | - | double | 1 | expr(makespan) |  |

## 制約

無し

## 目的

目的変数: expr

## 近傍 (Move)

| ノード | 種別 | 出力 | 説明 |
|---|---|---|---|
| [Node 1] move/permutation_ordered_resource_adjacent_swap_move | move | operation_order |  |
| [Node 2] move/permutation_ordered_relocate_move | move | operation_order |  |
| [Node 3] move/permutation_ordered_swap_move | move | operation_order |  |
| [Node 4] move/permutation_ordered_or_opt_move | move | operation_order |  |

## 付録: ノード一覧

| ID | 種別 | 名前 | 入力 | 出力 |
|---|---|---|---|---|
| 0 | invariant | ordered_inverse | operation_order | ordered_inverse |
| 1 | move | permutation_ordered_resource_adjacent_swap_move | - | operation_order |
| 2 | move | permutation_ordered_relocate_move | - | operation_order |
| 3 | move | permutation_ordered_swap_move | - | operation_order |
| 4 | move | permutation_ordered_or_opt_move | - | operation_order |
| 5 | invariant | forward_scheduling | operation_order | span, forward_scheduling_chains[0][0], forward_scheduling_chains[0][1], … ほか 5 件 |
| 6 | invariant | max | span | makespan, argmax |
| 7 | invariant | expr | makespan | expr |
