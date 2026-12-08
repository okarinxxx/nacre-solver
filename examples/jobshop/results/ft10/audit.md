# 解の検算 (自動出力)

## 概要

| 項目 | 値 |
|---|---|
| 制約 | 4 |
| 満たした制約 | 4 |
| 違反した制約 | 0 |
| 違反 (全件) | 0 |

## 制約

| # | 制約 | 条件 | 検査件数 | 違反件数 | 結果 |
|---|---|---|---|---|---|
| 1 | starts at or after time 0 | ∀t ∈ operation: 始(span[t]) ≥ 0 | 100 | 0 | 満たす |
| 2 | runs for its processing time | ∀t ∈ operation: 終(span[t]) − 始(span[t]) = duration[t] | 100 | 0 | 満たす |
| 3 | follows the job order | ∀l ∈ precedence: 始(span[later[l]]) ≥ 終(span[earlier[l]]) | 90 | 0 | 満たす |
| 4 | one operation at a time per machine | ∀m ∈ machine: {span[t] \| t ∈ operation : machine[t] = m} は互いに重ならない | 100 | 0 | 満たす |

## 違反

無し
