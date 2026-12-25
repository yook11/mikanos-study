# MikanOS 作業チートシート

## ビルドと起動

### 準備（ターミナルを開くたびに1回）

```bash
source ~/osbook/devenv/buildenv.sh
```

`<cstdint>` などのヘッダや newlib の場所を `make` に教えるための設定。
これを忘れると `'cstdint' file not found` になる。

### ビルドして QEMU で起動する（ふだんはこれ）

```bash
cd ~/workspace/mikanos && sh -eu build.sh run
```

カーネルと、Makefile がある `apps/` のアプリを全部ビルドし、ディスクに入れて起動する。
`run` を付けないと、ビルドだけで終わる。

### カーネルだけをビルドする（エラーがないか見たいとき）

```bash
cd ~/workspace/mikanos/kernel && make
```

### カーネルを一からビルドし直す

```bash
cd ~/workspace/mikanos/kernel && make clean && make
```

`make clean` は `*.o` だけを消す。`hankaku.bin` や `.*.d` は残る。

### ローダーをビルドする（Main.c を変えたときだけ）

```bash
cd ~/edk2 && source edksetup.sh && build
```

できあがるファイル：`~/edk2/Build/MikanLoaderX64/DEBUG_CLANG38/X64/Loader.efi`

### カーネルだけで起動する（アプリは入らない）

```bash
~/osbook/devenv/run_qemu.sh ~/edk2/Build/MikanLoaderX64/DEBUG_CLANG38/X64/Loader.efi ~/workspace/mikanos/kernel/kernel.elf
```

この方法だと、`rpn` などのアプリを打っても `no such command` になる。

## Git

### ブランチの使い方

- `main`：確認が終わった日の分だけを入れる
- `my_dayXX`：その日の作業用。`main` から切る
- `master`：本家 MikanOS の完成版（自分の作業とは別物。切り替えない）

### その日の作業を始める

```bash
git switch main && git pull
```

```bash
git switch -c my_day06
```

```bash
git push -u origin my_day06
```

### コミットしてプッシュする

```bash
git status --short
```

```bash
git add 変更したファイル 新しく作ったファイル
```

```bash
git commit -m "day06a: やったことを一言で"
```

```bash
git push
```

`disk.img` と、`apps/` のうち自分で書いていないアプリ（公式の完成版の残り）はコミットしない。自分で書いたアプリを追加したら `.gitignore` に `!apps/<名前>/` を足す。

### 作業ブランチを main に取り込む（その章が終わったら）

```bash
git switch main && git merge my_day06 && git push
```

PR で取り込みたいとき：

```bash
gh pr create --base main --head my_day06 --fill
```

## 本家のコードを見る

本家のタグ（`osbook_day05e` など）は手元にあるので、ダウンロードしなくても見られる。

### 本家のある日のファイルを表示する

```bash
git show osbook_day05e:kernel/console.cpp
```

### 本家のファイルを手元に持ってくる

```bash
git show osbook_day05c:kernel/hankaku.txt > kernel/hankaku.txt
```

### 本家でその日に何が変わったか見る

```bash
git diff osbook_day05d osbook_day05e --stat
```

```bash
git diff osbook_day05d osbook_day05e -- kernel/main.cpp
```

### 自分のファイルと本家を比べる（空白の違いは無視）

```bash
git diff --no-index -w <(git show osbook_day05e:kernel/main.cpp) kernel/main.cpp
```

## 中身を調べる

### .o や kernel.elf に入っている記号を見る

```bash
nm -C kernel/kernel.elf
```

`T`：関数の中身がある　`D`：データがある　`U`：別のファイルにある（未解決）　`A`：絶対値

### バイナリファイルの中身を見る

```bash
xxd -s 1040 -l 16 kernel/hankaku.bin
```

`-s` は何バイト目から、`-l` は何バイト分。

### ファイルを変えたら何が作り直されるか確かめる（実行はしない）

```bash
cd ~/workspace/mikanos/kernel && make -n -W graphics.hpp
```

## OS が再起動し続けるとき（トリプルフォルトの調べ方）

例外の処理中にさらに例外が起きると、CPU がリセットされて再起動する。
QEMU にログを取らせて、最初に起きた例外の場所を探す。

### 1. ログを取りながら起動する

```bash
cd ~/workspace/mikanos && QEMU_OPTS="-d int,cpu_reset -no-reboot -D qemu.log" sh -eu build.sh run
```

- `-d int`：割り込み・例外のたびにレジスタの中身を書く
- `-d cpu_reset`：CPU がリセットされたことを書く
- `-no-reboot`：再起動せずに止まる（画面も最後の状態で残る）
- `-D qemu.log`：ログをファイルに書く（大量に出る）

`run_image.sh` が `$QEMU_OPTS` をそのまま qemu に渡すので、前に付けるだけでよい。

### 2. 最初の例外を探す

```bash
grep -n "check_exception\|Triple" qemu.log
```

最初の `check_exception` の少し上にある `v=0d ... IP=...` と `RIP=...` を見る。

```
v=0d e=0000 ... IP=0008:0000000000111d55
RIP=0000000000111d55
RCX=c6c6c6c6c6c6c6c6     ← ピクセル色がポインタとして使われている、など
```

`check_exception old: 0xd new 0xd` → `old: 0x8 new 0xd` → `Triple fault` と続いたら、最初の1回が本当の原因。

| `v=` | 例外 |
|---|---|
| `0d` | 一般保護例外（#GP）。おかしなアドレスへのアクセスなど |
| `0e` | ページフォルト（#PF）。`CR2` に触ろうとしたアドレスが入る |
| `06` | 不正命令（#UD） |
| `08` | ダブルフォルト（例外処理中の例外） |

### 3. RIP からソースの行を調べる

```bash
llvm-addr2line -f -C -i -e ~/workspace/mikanos/kernel/kernel.elf 0x111d55
```

`-i` を付けると、インライン展開された呼び出し元も出る（例：`Window::Write` ← `InnerAreaWriter::Write`）。

### 4. 落ちた命令のまわりを見る

```bash
llvm-objdump -d -C --no-show-raw-insn --start-address=0x111d40 --stop-address=0x111d60 ~/workspace/mikanos/kernel/kernel.elf
```

どのレジスタをアドレスとして使って落ちたかを、ログのレジスタの値と照らし合わせる。

## よくあるエラー

| エラー | 原因 |
|---|---|
| `'cstdint' file not found` | `buildenv.sh` を読み込んでいない |
| `ld.lld: error: undefined symbol: ○○` | ○○ の入った .o が Makefile の `OBJS` にない、または .hpp と .cpp で引数が違う |
| `implicit declaration of function '○○'`（ローダー） | ○○ を宣言しているヘッダの `#include` がない |
| `undefined symbol: close`（`lseek` `read` `write` `fstat` `isatty` も） | newlib がファイル操作の関数を要求している。`newlib_support.c` に失敗を返すだけの関数を書く |
| `incomplete type "std::string"` | `#include <string>` がない（前方宣言だけ見えている） |
| `no such command: ○○`（OS のターミナル） | カーネルだけで起動している、または `apps/○○/Makefile` がない。`sh -eu build.sh run` で起動する |
| 再起動し続ける | 上の「トリプルフォルトの調べ方」 |
