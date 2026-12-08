# 実行例: ジョブショップ・スケジューリング

[English](README.md) | 日本語

ジョブショップの定番の問題 ft06 と ft10 を raden で解く例です。実行で出たものをすべて [`results/`](results) に置いているので、ビルドしなくても、トップの README に書いた特徴をファイルで確かめられます。

各ジョブは決まった順に並んだ作業からなり、各作業は 1 台の機械を決まった時間だけ使います。1 台の機械は同時に 1 つの作業しかできません。全ジョブを終える時刻 (メイクスパン) をできるだけ早くするのが目的です。

## 結果

| 問題 | 大きさ | 既知の最適値 | raden | 手数 | 時間 |
|---|---|---|---|---|---|
| ft06 | 6 ジョブ × 6 機械 | 55 | **55** (シード 1〜3) | 200,000 | 0.5 秒 |
| ft10 | 10 ジョブ × 10 機械 | 930 | **937〜941** (シード 1〜5、最適値より 0.8〜1.2% 大きい) | 20,000,000 | 約 85 秒 |

1 スレッド、Windows、MSVC 19.50 の Release、AMD Ryzen 7 7800X3D で測りました。同じシードなら結果は毎回同じです。ft10 は 1963 年に出され、最適性が証明されたのは 1989 年という難しい問題です。素朴な焼きなまし法のまま、最適値の約 1% 以内に届いています。

## 出力ファイルの内容

| ファイル | 内容 |
|---|---|
| [`model.md`](results/ft10/model.md) | ライブラリが書き出したモデル定義です。決定変数・派生変数・目的・近傍と、ノードのつながりが分かります。コードを読まずにモデルの設計を確かめられます。 |
| [`solve.log`](results/ft10/solve.log) | ライブラリが記録した実行の経過です。最初に整合性チェック (ランダムな 1,000 手で、差分計算の結果を全体の再計算と突き合わせる) があり、続けて探索の推移が並びます。 |
| [`progress.csv`](results/ft10/progress.csv) | 1 万手ごとの評価値・最良値・受理率・温度です。 |
| [`schedule.csv`](results/ft10/schedule.csv) | 見つけた日程です。各作業の開始と終了の時刻が並びます。 |
| [`audit.md`](results/ft10/audit.md) | その日程の独立した検算です。最適化のモデルを使わずに、問題の規則を入力データから書き直し、出てきた開始・終了の時刻を判定します。 |
| [`audit_broken.md`](results/ft10/audit_broken.md) | 日程の 1 つの作業を 1 時刻だけ早めた写しに、同じ検算をかけた結果です。重なった機械と 2 つの作業を名指しします。 |

## コード

[`main.cpp`](main.cpp) は約 290 行で、コメントは英語と日本語の両方で書いています。要になるのは次の 2 か所です。

- **モデル** (`BuildModel`): 決めるのは全作業の並び順だけです。`ForwardScheduling` がその並びから開始と終了の時刻を求めます。各作業は、同じジョブの直前の作業と、同じ機械の直前の作業が終わってから始まります。手を打つと、raden はその手が影響する作業だけを計算し直します。
- **検算** (`Audit`): 入力データと出てきた時刻に対する式で、4 つの規則を書いています。モデルとコードを共有しないので、モデルの誤りが検算に紛れ込みません。

## ビルドと実行

CMake、C++20 のコンパイラ、Boost 1.90.0 と spdlog 1.17.0 のヘッダが要ります。

```sh
cmake -S examples/jobshop -B build/jobshop -DCMAKE_BUILD_TYPE=Release \
      -DBOOST_INCLUDE_DIR=/path/to/boost/include -DSPDLOG_INCLUDE_DIR=/path/to/spdlog/include
cmake --build build/jobshop --config Release
build/jobshop/jobshop examples/jobshop/data/ft10.txt out/ft10 20000000 1
```

引数は、問題のファイル、出力先、手数 (既定 1,000,000)、シード (既定 1) です。

## データ

ft06 と ft10 の出典は H. Fisher and G. L. Thompson (1963), *Probabilistic learning combinations of local job-shop scheduling rules*, J. F. Muth and G. L. Thompson (eds.), *Industrial Scheduling*, Prentice Hall です。[`data/`](data) のファイルは J. E. Beasley の [OR-Library](https://people.brunel.ac.uk/~mastjjb/jeb/orlib/jobshopinfo.html) から取りました。
