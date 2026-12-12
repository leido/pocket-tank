#!/usr/bin/env python3
"""Writes rt/patches/0005-battery.patch: the Surface RT's own battery on the pill and the battery page. Upstream's
simulator has no gauge: a pretend cell starts at 72% and drains and charges at made-up rates. This reads the kernel's
gauge (/sys/class/power_supply/surface-rt-battery and its AC adapter) once a second, as the boards feed battery_tick;
PT_BATTERY=0, or a machine with no such battery: the pretend cell, as it was. P (the pretend cable) moves nothing
while the real one is read. Run in a clean worktree of rt/UPSTREAM_COMMIT with 0001..0004 applied and staged: git
diff is the patch (rt/README.md, "Following upstream")."""
import subprocess, sys
p = 'sim/main.c'; s = open(p).read()
def rep(a, b, cnt=1):
    global s
    assert s.count(a) == cnt, (a[:80], s.count(a))
    s = s.replace(a, b)

rep(r'''static int sim_bat_gauge(void) { return (int)(sim_bat_pct + 0.5f); }
''', r'''static int sim_bat_gauge(void) { return (int)(sim_bat_pct + 0.5f); }
/* the Surface RT's own battery (rt/patches/0005): the kernel's gauge, read once a second. PT_BATTERY=0, or a machine
 * with no such battery: the pretend cell above, as it was */
static bool sim_bat_real = true;        /* until PT_BATTERY, or the first read, says otherwise */
static bool sim_bat_asked, sim_bat_said;   /* (what it says goes to stderr: stdout is a pipe under systemd, and waits for its buffer) */
static void sim_bat_read(void) {
    if (!sim_bat_asked) { sim_bat_asked = true; const char *e = getenv("PT_BATTERY"); if (e && e[0] == '0' && !e[1]) sim_bat_real = false; }
    if (!sim_bat_real) return;
    FILE *f = fopen("/sys/class/power_supply/surface-rt-battery/capacity", "r");
    int pct = -1;
    if (f) { if (fscanf(f, "%d", &pct) != 1) pct = -1; fclose(f); }
    if (pct < 0 || pct > 100) {                      /* no such gauge (another machine), or it went away: the pretend cell */
        fprintf(stderr, "battery: no gauge under /sys/class/power_supply/surface-rt-battery - the pretend cell\n");
        sim_bat_real = false; return;
    }
    int ac = 0;
    if ((f = fopen("/sys/class/power_supply/surface-rt-ac-adapter/online", "r"))) { if (fscanf(f, "%d", &ac) != 1) ac = 0; fclose(f); }
    char st[24] = ""; bool charging = false;
    if ((f = fopen("/sys/class/power_supply/surface-rt-battery/status", "r"))) { if (fscanf(f, "%23s", st) == 1) charging = !strcmp(st, "Charging"); fclose(f); }
    if (!sim_bat_said) { sim_bat_said = true;
        fprintf(stderr, "battery: the Surface RT's own, from the kernel's gauge (first read %d%%, %s)\n", pct, !ac ? "on battery" : charging ? "charging" : "cable in"); }
    sim_bat_pct = (float)pct;
    sim_bat_state = !ac ? BAT_ON_BATTERY : charging ? BAT_CHARGING : pct >= 100 ? BAT_FULL : BAT_PLUGGED;   /* cable in, resting short of full */
}
''')

rep(r'''        if (sim_bat_state == BAT_ON_BATTERY) sim_bat_pct = fmaxf(0, sim_bat_pct - BAT_DRAIN_DEFAULT / 3600 * dt);
        else if (sim_bat_state == BAT_CHARGING''', r'''        sim_bat_read();
        if (!sim_bat_real && sim_bat_state == BAT_ON_BATTERY) sim_bat_pct = fmaxf(0, sim_bat_pct - BAT_DRAIN_DEFAULT / 3600 * dt);
        else if (!sim_bat_real && sim_bat_state == BAT_CHARGING''')

rep(r'''            sim_bat_state = BAT_ON_POWER(sim_bat_state) ? BAT_ON_BATTERY : sim_bat_gauge() >= 100 ? BAT_FULL : BAT_CHARGING;''',
    r'''            if (sim_bat_real) fprintf(stderr, "battery: the Surface RT's own (the kernel's gauge): P moves no cable\n");
            else sim_bat_state = BAT_ON_POWER(sim_bat_state) ? BAT_ON_BATTERY : sim_bat_gauge() >= 100 ? BAT_FULL : BAT_CHARGING;''')

open(p, 'w').write(s)
sys.stdout.write(subprocess.run(['git', 'diff'], capture_output=True, text=True, check=True).stdout)
