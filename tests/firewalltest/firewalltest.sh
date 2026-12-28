#!/bin/bash
# firewalltest.sh SOURCE: the Firewall window's reading of ufw (its listings, on and off, as ufw 0.36 words them; what may be typed),
# with sanitizers; and its helper, a copy of it with a pretend ufw in the place of the machine's: what each command runs, what it refuses,
# what's left when something goes wrong half way. Neither ufw nor the machine's settings are touched. Prints problems only
D=$(dirname "$(readlink -f "$0")")
R=$(readlink -f "${1:-$D/../..}")
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir "$T/bin" "$T/etc"

# ---------- what's read ----------
cat > "$T/on" <<'W'
Status: active
Logging: on (medium)
Default: reject (incoming), deny (outgoing), disabled (routed)
New profiles: skip

To                         Action      From
--                         ------      ----
22/tcp                     ALLOW IN    Anywhere
--numbered--
Status: active

     To                         Action      From
     --                         ------      ----
[ 1] 22/tcp                     ALLOW IN    Anywhere                  
[ 2] 80,443/tcp                 LIMIT IN    192.168.0.0/24             (log)
[ 3] 25                         DENY OUT    Anywhere                   (out)
[ 4] 26                         REJECT OUT  Anywhere                   (log, out)
[ 5] 5900                       DENY IN     Anywhere                   # not ALLOW IN any more (out)
[ 6] Anywhere on eth1           ALLOW FWD   10.0.0.0/8 on eth0        
[ 7] Apache Full                ALLOW IN    Anywhere                  
[ 8] 2001:db8:1111:2222:3333:4444:5555:6666 8080/tcp ALLOW IN    2001:db8::/32              # família ação ção
[ 9] 22/tcp (v6)                ALLOW IN    Anywhere (v6)             
[10] Anywhere                   DENY IN     10.1.2.3                   (log-all)
--apps--
Available applications:
  Apache Full
  Foo+Bar
W
cat > "$T/off" <<'W'
Status: inactive
Logging: on (low)
Default: allow (incoming), reject (outgoing)
--added--
Added user rules (see 'ufw status' for running firewall):
ufw allow 22/tcp
ufw limit 'Apache Full' comment 'the ALLOW IN one'
ufw deny out log 25
ufw allow from 10.0.0.0/8 to any port 80,443 proto tcp
ufw reject out on eth0 to 1.2.3.4 app OpenSSH
ufw deny in on eth0
ufw route allow in on eth0 out on eth1 from 10.0.0.0/8 to any port 53 proto udp
ufw allow from fe80::1
ufw allow to any proto esp
--apps--
W
printf 'Status: inactive\nLogging: off\nDefault: deny (incoming), allow (outgoing)\n--added--\nAdded user rules (see '\''ufw status'\'' for running firewall):\n(None)\n--apps--\n' > "$T/none"
printf 'something else altogether\n' > "$T/odd"
printf 'Other: firewalld\nOther: nftables\nStatus: active\n--numbered--\n--apps--\nOther: iptables\n' > "$T/two"
printf "Other: nftables\ndeskpad-firewall-helper: ufw isn't installed\n" > "$T/noufw"
{ printf 'Status: active\n--numbered--\n'; for i in $(seq 700); do printf '[%2d] %d/tcp ALLOW IN Anywhere\n' $i $i; done
  printf '[701]\n[] ALLOW IN x\n[ 7\n[-3] 1 ALLOW IN x\n[ 9] %s ALLOW IN Anywhere\n--apps--\n' "$(printf 'é%.0s' $(seq 900))"
  for i in $(seq 300); do echo "  App$i"; done; } > "$T/many"
{ echo 'Status: inactive'; echo '--added--'; printf 'ufw\nufw \nufw route\nufw allow in on\nufw allow from\nufw allow port\nufw deny '\''open\nufw allow 1 comment '\''\n'; } > "$T/broken"
cat > "$T/want" <<'W'
on: read 1 active 1 in 2 out 1 log 2, 10 rules, 2 programs
  1|22/tcp|ALLOW|in|Anywhere|
  2|80,443/tcp|LIMIT|in|192.168.0.0/24 (log)|
  3|25|DENY|out|Anywhere|
  4|26|REJECT|out|Anywhere (log)|
  5|5900|DENY|in|Anywhere # not ALLOW IN any more (out)|
  6|Anywhere on eth1|ALLOW|through|10.0.0.0/8 on eth0|
  7|Apache Full|ALLOW|in|Anywhere|
  8|2001:db8:1111:2222:3333:4444:5555:6666 8080/tcp|ALLOW|in|2001:db8::/32 # família ação ção|
  9|22/tcp (v6)|ALLOW|in|Anywhere (v6)|
  10|Anywhere|DENY|in|10.1.2.3 (log-all)|
  app Apache Full
  app Foo+Bar
off: read 1 active 0 in 0 out 2 log 1, 9 rules, 0 programs
  0|22/tcp|ALLOW|in|Anywhere|allow 22/tcp
  0|Apache Full|LIMIT|in|Anywhere # the ALLOW IN one|limit 'Apache Full' comment 'the ALLOW IN one'
  0|25|DENY|out|Anywhere (log)|deny out log 25
  0|80,443/tcp|ALLOW|in|10.0.0.0/8|allow from 10.0.0.0/8 to any port 80,443 proto tcp
  0|1.2.3.4 OpenSSH|REJECT|out|Anywhere on eth0|reject out on eth0 to 1.2.3.4 app OpenSSH
  0|Anywhere on eth0|DENY|in|Anywhere|deny in on eth0
  0|53/udp on eth1|ALLOW|through|10.0.0.0/8 on eth0|route allow in on eth0 out on eth1 from 10.0.0.0/8 to any port 53 proto udp
  0|Anywhere|ALLOW|in|fe80::1|allow from fe80::1
  0|Anywhere/esp|ALLOW|in|Anywhere|allow to any proto esp
none: read 1 active 0 in 1 out 0 log 0, 0 rules, 0 programs
odd: read 0 active 0 in 1 out 0 log 0, 0 rules, 0 programs
two: read 1 active 1 in 1 out 0 log 0, 0 rules, 0 programs, also firewalld
noufw: read 0 active 0 in 1 out 0 log 0, 0 rules, 0 programs, also nftables
many: read 1 active 1 in 1 out 0 log 0, 512 rules, 128 programs
22 = 1
5000:5010 = 1
80,443,6881:6889 = 1
65535 = 1
0 = 0
65536 = 0
99999999999999999999 = 0
5010:5000 = 0
22:22 = 0
22, = 0
,22 = 0
1:2:3 = 0
 22 = 0
-1 = 0
22;id = 0
 = 0
1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 = 1
1,2,3,4,5,6,7,8,9,10,11,12,13,14,15:16 = 0
any = 1
192.168.0.10 = 1
192.168.0.0/24 = 1
10.0.0.0/255.0.0.0 = 1
fe80::1 = 1
2001:db8::/32 = 1
1.2.3.4/33 = 0
fe80::/129 = 0
1.2.3 = 0
1.2.3.4/ = 0
any/24 = 0
nynyny = 0
 = 0
W
(cd "$T" && cc -std=gnu11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" -I"$R/apps/firewall" "$D/firewalltest.c" "$R/apps/firewall/ufw.c" -o t 2>&1 | grep -E 'error|warning')
if [ -x "$T/t" ]; then
	"$T/t" "$T/on" "$T/off" "$T/none" "$T/odd" "$T/two" "$T/noufw" "$T/many" > "$T/got" 2> "$T/err"
	a=(); while IFS= read -r l; do a+=(ports "$l"); done < <(sed -n '/^22 = 1$/,/^any = 1$/p' "$T/want" | sed '$d; s/ = [01]$//')
	while IFS= read -r l; do a+=(from "$l"); done < <(sed -n '/^any = 1$/,$p' "$T/want" | sed 's/ = [01]$//')
	"$T/t" "${a[@]}" >> "$T/got" 2>> "$T/err"
	# (the many: counted, not listed)
	diff "$T/want" <(sed '/^many:/,/^22 = 1$/{/^  /d}' "$T/got") | grep '^[<>]' | sed 's/^</expected/; s/^>/got     /'
	"$T/t" "$T/broken" >/dev/null 2>> "$T/err"
	head -20 "$T/err"
fi

# ---------- the helper ----------
cat > "$T/bin/ufw" <<'W'
#!/bin/sh
# (what it's asked, a line each; how it answers: the files beside)
T=${0%/bin/ufw}
printf '%s' "$#" >> "$T/asked"; for a; do printf '|%s' "$a" >> "$T/asked"; done; echo >> "$T/asked"
[ -z "${LC_ALL:-}" ] && [ "${LC_MESSAGES:-}" = C ] && [ "${LANGUAGE:-}" = C ] || echo "not in English" >> "$T/asked"
case "$*" in
"status verbose") cat "$T/verbose";;
"status numbered") cat "$T/numbered";;
"show added") cat "$T/added";;
"app list") printf 'Available applications:\n  Apache Full\n';;
"--force reset") for i in 1 2 3 4 5 6 7 8 9; do echo "Backing up $i"; sleep 0.02; done; echo done > "$T/reset";;
*"proto udp"*) [ ! -e "$T/noudp" ] || { echo "ERROR: problem running ufw-init" >&2; exit 1; }; echo "Rule added";;
*) if [ -e "$T/skip" ]; then echo "Skipping adding existing rule"; else echo "Rule added"; fi;;
esac
W
# (which services are on: those named in "$T/services")
cat > "$T/bin/systemctl" <<'W'
#!/bin/sh
[ "$1 $2" = "is-active --quiet" ] && grep -Fxqs -e "${3%.service}" "${0%/bin/systemctl}/services"
W
chmod +x "$T/bin/ufw" "$T/bin/systemctl"
H=$T/helper
sed "s|^PATH=[^;]*;|PATH=$T/bin:/usr/bin:/bin;|; s|/etc/|$T/etc/|g" "$R/data/deskpad-firewall-helper" > "$H"
grep -q "^PATH=$T/bin:" "$H" || { echo "the helper's PATH isn't where it was: not run"; exit 1; }
sed -n '/--numbered--/,/--apps--/p' "$T/on" | sed '1d;$d' > "$T/numbered"
sed -n '/--added--/,/--apps--/p' "$T/off" | sed '1d;$d' > "$T/added"
echo 'Status: active' > "$T/verbose"
h() { : > "$T/asked"; LC_ALL=pt_BR.UTF-8 sh "$H" "$@" > "$T/said" 2>&1; code=$?; }
is() {   # is WHAT CODE ASKED...: what it exited with, and what ufw was asked
	local what=$1 want=$2; shift 2
	[ $code = "$want" ] || echo "$what: it exited with $code, not $want ($(head -n 1 "$T/said"))"
	printf '%s\n' "$@" | grep . | diff - "$T/asked" > "$T/d" || { echo "$what: ufw was asked:"; sed 's/^/    /' "$T/asked"; }
}
no() { h "$@"; [ $code != 0 ] && [ ! -s "$T/asked" ] || echo "not refused: $(printf '<%s> ' "$@")"; }

h status; is 'status, on' 0 '2|status|verbose' '2|status|numbered' '2|app|list'
echo 'Status: inactive' > "$T/verbose"
printf 'IPV6=yes\n# DEFAULT_INPUT_POLICY="REJECT"\nDEFAULT_INPUT_POLICY="ACCEPT"\nDEFAULT_OUTPUT_POLICY="REJECT"\n' > "$T/etc/ufw.default"; mkdir -p "$T/etc/default" "$T/etc/ufw"
mv "$T/etc/ufw.default" "$T/etc/default/ufw"; printf 'ENABLED=no\nLOGLEVEL=medium\n' > "$T/etc/ufw/ufw.conf"
h status; is 'status, off' 0 '2|status|verbose' '2|show|added' '2|app|list'
for l in 'Default: allow (incoming), reject (outgoing)' 'Logging: on (medium)' 'ufw allow 22/tcp'; do grep -Fxq -e "$l" "$T/said" || echo "status, off: it doesn't say \"$l\""; done
# (other firewalls: said first, with ufw there or not, and asked about only for the status)
others() { grep '^Other: ' "$T/said" | tr '\n' ' '; }
[ -z "$(others)" ] || echo "another firewall that isn't on: $(others)"
printf 'nftables\nfirewalld\nsshd\n' > "$T/services"
h status; [ "$(others)" = 'Other: firewalld Other: nftables ' ] || echo "firewalld and nftables on: $(others)"
[ "$(head -n 1 "$T/said")" = 'Other: firewalld' ] || echo "other firewalls aren't said first"
mv "$T/bin/ufw" "$T/bin/ufw.away"
if ! PATH=/usr/bin:/bin command -v ufw >/dev/null; then
	h status; [ $code != 0 ] && [ "$(others)" = 'Other: firewalld Other: nftables ' ] && grep -q "isn't installed" "$T/said" || echo "without ufw: $(cat "$T/said")"
	h enable; [ $code != 0 ] && [ -z "$(others)" ] || echo "turned on without ufw: $(cat "$T/said")"
fi
mv "$T/bin/ufw.away" "$T/bin/ufw"; rm "$T/services"
h rule allow in 22 any any; is 'a port' 0 '8|allow|in|from|any|to|any|port|22'
h rule deny out 80,443 tcp fe80::/64; is 'several' 0 '10|deny|out|from|fe80::/64|to|any|port|80,443|proto|tcp'
R1='10|allow|in|from|any|to|any|port|5000:5010|proto'
h rule allow in 5000:5010 any any; is 'a range for both protocols' 0 "$R1|tcp" "$R1|udp"
: > "$T/noudp"
h rule allow in 5000:5010 any any; is "a range for both, udp's failing" 1 "$R1|tcp" "$R1|udp" '12|--force|delete|allow|in|from|any|to|any|port|5000:5010|proto|tcp'
grep -q 'problem running' "$T/said" || echo "a range for both, udp's failing: why isn't said"
: > "$T/skip"
h rule allow in 5000:5010 any any; is "a range for both, udp's failing, tcp's there before" 1 "$R1|tcp" "$R1|udp"
rm "$T/noudp" "$T/skip"
h app allow 'Apache Full'; is 'a program' 0 '2|allow|Apache Full'
h app limit 'Foo+Bar'; is 'a program with a plus' 0 '2|limit|Foo+Bar'
l=$(sed -n 's/^\(\[ 5\].*\)/\1/p' "$T/numbered")
h delete 5 "$l"; is 'a rule deleted' 0 '2|status|numbered' '3|--force|delete|5'
h delete 5 "${l/5900/5901}"; is "a rule that isn't there any more" 1 '2|status|numbered'
h delete 4 "$l"; [ $code != 0 ] && ! grep -q delete "$T/asked" || echo "a rule by another's number: it's deleted"
h delete-added 'allow 22/tcp'; is 'a rule deleted, off' 0 '2|show|added' '4|--force|delete|allow|22/tcp'
h delete-added "limit 'Apache Full' comment 'the ALLOW IN one'"; is 'a program deleted, off' 0 '2|show|added' '4|--force|delete|limit|Apache Full'
h delete-added 'route allow in on eth0 out on eth1 from 10.0.0.0/8 to any port 53 proto udp'
is 'a routed rule deleted, off' 0 '2|show|added' '18|--force|route|delete|allow|in|on|eth0|out|on|eth1|from|10.0.0.0/8|to|any|port|53|proto|udp'
h delete-added 'allow 23/tcp'; is "a rule that isn't there, off" 1 '2|show|added'
h default incoming reject; is 'a policy' 0 '3|default|reject|incoming'
h logging high; is 'logging' 0 '2|logging|high'
h enable; is 'on' 0 '2|--force|enable'
# (the window closed in the middle of it: nobody reads what it says)
rm -f "$T/reset"; sh "$H" reset 2>&1 | : ; for i in $(seq 40); do [ -e "$T/reset" ] && break; sleep 0.05; done
[ -e "$T/reset" ] || echo "restoring the defaults stops half way when the window's closed"
# (what's typed never gets to it as anything else)
no; no nonsense; no rule allow in '22;id' tcp any; no rule allow in '$(id)' tcp any; no rule allow in 22 tcp '-x'; no rule allow in 22 tcp 'any to any'
no rule allow in 22 icmp any; no rule allow through 22 tcp any; no rule permit in 22 tcp any; no rule allow in -1 tcp any; no rule allow in 22 tcp
no app allow '-x'; no app allow 'a;id'; no app allow ''; no app 'delete' x; no delete '1 2' x; no delete -1 x; no delete 5; no delete 5 'x'; no delete-added ''; no delete-added '--x'
no default incoming all; no default routed allow; no logging full; no logging 'low;id'
grep -q "not in English" "$T/asked" && echo "ufw isn't made to speak English"
exit 0
