#!/bin/sh
# End-to-end tests for bndl on a Linux host: the real bndl (built by bcc) installs packages from a
# local copy of the sample repository, using bcc to build them. Needs gcc and sha256sum.
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
T=/tmp/bndl_test
export ASAN_OPTIONS=detect_leaks=0
rm -rf $T; mkdir -p $T
fails=0
pass() { echo "ok    $1"; }
bad()  { echo "FAIL  $1"; fails=$((fails+1)); }
# expect NAME "substring" COMMAND... : the command must fail and mention the substring
expect_fail() { name=$1; sub=$2; shift 2; out=$("$@" 2>&1); rc=$?; case "$out" in *"$sub"*) [ $rc -ne 0 ] && pass "$name" || bad "$name (exit 0)";; *) bad "$name: wanted '$sub', got: $out";; esac; }
expect_out()  { name=$1; sub=$2; shift 2; out=$("$@" 2>&1); case "$out" in *"$sub"*) pass "$name";; *) bad "$name: wanted '$sub', got: $out";; esac; }

gcc -std=gnu11 -O1 -g -fsanitize=undefined -o $T/bcc bcc/main.c bcc/util.c bcc/lex.c bcc/pp.c bcc/parse.c bcc/codegen.c bcc/os_host.c bcc/rt_embed.c || exit 1
gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -o $T/bndl-index tools/bndl-index.c || exit 1
$T/bcc bndl/bndl.c -o $T/bndl || { echo "FAIL  bcc cannot build bndl"; exit 1; }
pass "bcc builds bndl"

# a fresh copy of the sample repository
cp -r bndl-repo $T/repo
$T/bndl-index $T/repo >/dev/null && pass "bndl-index writes the index" || bad "bndl-index"
$T/bndl-index --check $T/repo >/dev/null && pass "index is up to date" || bad "index check"

# every hash in the index agrees with sha256sum
good=1
for d in $(cd $T/repo && ls -d */*/*); do
    for f in $(cd $T/repo/$d && ls); do
        want=$(sha256sum $T/repo/$d/$f | cut -d' ' -f1)
        grep -q "\"$f\", \"size\": [0-9]*, \"sha256\": \"$want\"" $T/repo/index.json || good=0
    done
done
[ $good = 1 ] && pass "index hashes match sha256sum" || bad "index hashes"

B="$T/bndl --root $T/root --repo $T/repo --cc $T/bcc"
expect_fail "install before update" "use: bndl update" $B install hello
expect_out  "update" "3 packages available" $B update
expect_out  "search" "Guess the number" $B search
expect_out  "search filter" "Primes" $B search prime
out=$($B search game 2>&1); case "$out" in *guess*) case "$out" in *hello*) bad "search game shows hello";; *) pass "search game";; esac;; *) bad "search game";; esac
expect_out  "info" "Versions:    1.0 1.1" $B info hello

expect_out  "install latest" "Installed hello 1.1" $B install hello
[ -x $T/root/apps/bin/hello ] && pass "binary installed" || bad "binary missing"
expect_out  "installed program runs" "version 1.1" $T/root/apps/bin/hello a b
expect_out  "list" "hello          1.1" $B list
expect_out  "reinstall is a no-op" "already installed" $B install hello
expect_out  "pinned reinstall is a no-op" "already installed" $B install hello=1.1
expect_out  "install an older version" "Installed hello 1.0" $B install hello=1.0
expect_out  "older program runs" "Hello from a bndl package!" $T/root/apps/bin/hello
expect_out  "list shows the update" "(update available)" $B list
expect_out  "upgrade" "Installed hello 1.1" $B upgrade
expect_out  "upgrade when current" "up to date" $B upgrade
expect_out  "install two at once" "Installed primes 1.0" $B install guess primes
expect_out  "primes runs" "25 primes up to 100" $T/root/apps/bin/primes 100
out=$(printf '50\n' | $T/root/apps/bin/guess 2>&1); case "$out" in *Higher*|*Lower*|*"Yes!"*) pass "guess runs";; *) bad "guess runs: $out";; esac
out=$($B list 2>&1); case "$out" in *guess*primes*|*primes*guess*) pass "list shows every package";; *) bad "list shows every package: $out";; esac
$B install hello=1.0 >/dev/null; $B install primes >/dev/null
$B install hello >/dev/null; out=$($B upgrade 2>&1); case "$out" in *"up to date"*) pass "upgrade with several packages";; *) bad "upgrade with several packages: $out";; esac
expect_out  "remove" "Removed hello" $B remove hello
[ ! -e $T/root/apps/bin/hello ] && [ ! -d $T/root/apps/hello ] && pass "remove deletes the files" || bad "files left after remove"
out=$($B list 2>&1); case "$out" in *hello*) bad "removed package still listed";; *primes*) pass "list after remove";; *) bad "list after remove: $out";; esac
expect_fail "remove something not installed" "not installed" $B remove hello
expect_fail "unknown package" "no package named" $B install nosuchthing
expect_fail "unknown version" "no version" $B install hello=9.9

# repository setting
expect_out "repo set" "Repository set to" $B repo $T/repo
expect_out "repo show" "$T/repo" $B repo

# a malformed package catalog must not be accepted as an available package list
cp -r $T/repo $T/repo_bad_index
printf '{"format":1,"apps":{}}\n' > $T/repo_bad_index/index.json
B_BAD_INDEX="$T/bndl --root $T/root_bad_index --repo $T/repo_bad_index --cc $T/bcc"
expect_fail "apps must be an array" "package list is not valid" $B_BAD_INDEX update

# tampering: a changed file must be refused and nothing installed
cp -r $T/repo $T/repo2
sed -i 's/Hello from/Jello from/' $T/repo2/tools/hello/1.1/hello.c       # same size, different content
B2="$T/bndl --root $T/root2 --repo $T/repo2 --cc $T/bcc"
$B2 update >/dev/null
expect_fail "modified file is refused" "does not match its checksum" $B2 install hello
[ ! -d $T/root2/apps ] && pass "nothing installed after a bad checksum" || bad "files written after a bad checksum"
echo "/* longer now */" >> $T/repo2/tools/primes/1.0/primes.c
expect_fail "grown file is refused" "larger than expected" $B2 install primes
expect_fail "stale index is caught" "out of date" $T/bndl-index --check $T/repo2

# a hostile index must not write outside the install directory
cp -r $T/repo $T/repo3
sed 's#"path": "hello.c"#"path": "../../../evil.c"#' $T/repo3/index.json > $T/repo3/index.tmp && mv $T/repo3/index.tmp $T/repo3/index.json
B3="$T/bndl --root $T/root3 --repo $T/repo3 --cc $T/bcc"
$B3 update >/dev/null
expect_fail "path traversal in the index" "damaged" $B3 install hello=1.1
[ ! -e $T/evil.c ] && [ ! -e $T/root3/evil.c ] && pass "nothing written outside the root" || bad "file escaped the root"
sed 's#"size": 192#"size": 19#' $T/repo/index.json > $T/repo3/index.json
$B3 update >/dev/null
expect_fail "size that disagrees with the file" "larger than expected" $B3 install hello=1.0

# a package that does not compile leaves nothing behind
cp -r $T/repo $T/repo4
mkdir -p $T/repo4/tools/broken/1.0
cat > $T/repo4/tools/broken/1.0/manifest.json <<'EOM'
{ "format": 1, "name": "broken", "version": "1.0", "category": "tools", "title": "Broken", "description": "does not compile", "main": "broken.c" }
EOM
echo 'int main(void) { return x; }' > $T/repo4/tools/broken/1.0/broken.c
$T/bndl-index $T/repo4 >/dev/null
B4="$T/bndl --root $T/root4 --repo $T/repo4 --cc $T/bcc"
$B4 update >/dev/null
expect_fail "build failure" "building broken failed" $B4 install broken
out=$($B4 list 2>&1); case "$out" in *broken*) bad "failed package was recorded";; *) pass "failed package is not recorded";; esac
[ -z "$(ls -A $T/root4/apps/bin 2>/dev/null)" ] && [ ! -d $T/root4/apps/broken ] && pass "failed build leaves no files" || bad "files left after a failed build"
expect_fail "missing compiler" "cannot run" $T/bndl --root $T/root4 --repo $T/repo4 --cc /nonexistent/cc install primes

# a failed update must leave the previously installed version intact
cp -r bndl-repo $T/repo5
$T/bndl-index $T/repo5 >/dev/null
B5="$T/bndl --root $T/root5 --repo $T/repo5 --cc $T/bcc"
$B5 update >/dev/null
$B5 install hello=1.1 >/dev/null
mkdir -p $T/repo5/tools/hello/1.2
cat > $T/repo5/tools/hello/1.2/manifest.json <<'EOM'
{ "format": 1, "name": "hello", "version": "1.2", "category": "tools", "title": "Hello", "description": "Broken update", "main": "hello.c" }
EOM
echo 'int main(void) { return x; }' > $T/repo5/tools/hello/1.2/hello.c
$T/bndl-index $T/repo5 >/dev/null
$B5 update >/dev/null
expect_fail "failed update" "building hello failed" $B5 install hello=1.2
expect_out "old version survives failed update" "version 1.1" $T/root5/apps/bin/hello
expect_out "installed version remains recorded" "hello          1.1" $B5 list

# a package cannot replace another package's installed executable
cp -r bndl-repo $T/repo6
sed -i 's/"main": "guess.c"/"main": "guess.c", "output": "hello"/' $T/repo6/games/guess/1.0/manifest.json
$T/bndl-index $T/repo6 >/dev/null
B6="$T/bndl --root $T/root6 --repo $T/repo6 --cc $T/bcc"
$B6 update >/dev/null
$B6 install hello >/dev/null
expect_fail "output collision is refused" "not owned by package guess" $B6 install guess
expect_out "existing package remains intact" "version 1.1" $T/root6/apps/bin/hello

# bndl-index rejects bad packages
check_index() { name=$1; sub=$2; setup=$3; rm -rf $T/r5; cp -r bndl-repo $T/r5; eval "$setup"; expect_fail "$name" "$sub" $T/bndl-index $T/r5; }
check_index "name differs from the folder" "must be \"hello\"" "sed -i 's/\"name\": \"hello\"/\"name\": \"helo\"/' $T/r5/tools/hello/1.0/manifest.json"
check_index "main file missing" "does not exist" "rm $T/r5/tools/hello/1.0/hello.c"
check_index "manifest missing" "manifest.json is missing" "rm $T/r5/tools/hello/1.0/manifest.json"
check_index "bad version folder" "not a valid version" "mv $T/r5/tools/hello/1.0 '$T/r5/tools/hello/v 1'"
check_index "manifest is not JSON" "manifest.json:" "echo '{ nope' > $T/r5/tools/hello/1.0/manifest.json"
check_index "unsafe file name" "file names may only" "touch '$T/r5/tools/hello/1.0/bad name.c'"
check_index "upper case package folder" "lower case" "mkdir -p $T/r5/tools/Hello/1.0"
check_index "version in manifest differs" "\"version\" must be" "sed -i 's/\"version\": \"1.0\"/\"version\": \"2.0\"/' $T/r5/tools/hello/1.0/manifest.json"

[ $fails -eq 0 ] && echo "all bndl tests passed" || echo "$fails bndl test(s) FAILED"
exit $fails
