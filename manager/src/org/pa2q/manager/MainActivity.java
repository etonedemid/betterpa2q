package org.pa2q.manager;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.function.Consumer;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * ELITa Manager: moves the Galaxy S25+ from Android to its Arch Linux side.
 * All partition work is in assets/pa2qctl.sh, run through su; this class
 * draws the page, asks before anything that writes and shows the output.
 */
public class MainActivity extends Activity {
    static final String ACTION_BOOT = "org.pa2q.manager.BOOT";

    private static final String DATA = "/data/adb/pa2q-manager";
    private static final String CTL = DATA + "/bin/pa2qctl.sh";
    private static final int PICK_IMAGE = 1;

    // Tokyo Night, like the Arch side's desktop
    private static final int BG = 0xFF16161E;
    private static final int CARD = 0xFF1F2335;
    private static final int LINE = 0xFF2A2F45;
    private static final int FG = 0xFFC0CAF5;
    private static final int DIM = 0xFF7F88B0;
    private static final int ACCENT = 0xFF7AA2F7;
    private static final int OK = 0xFF9ECE6A;
    private static final int WARN = 0xFFE0AF68;
    private static final int BAD = 0xFFF7768E;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final List<View> actions = new ArrayList<>();
    private final Map<String, TextView> rows = new HashMap<>();
    private final Map<String, String> status = new HashMap<>();

    private String suFlags;
    private boolean busy;
    private boolean bootRequested;
    private String pickedSlot;
    private LinearLayout page;
    private ProgressBar progress;
    private View stateDot;
    private TextView stateText, kernelText, storageText, hintText, mountTitle;
    private ProgressBar storageBar;
    private TextView bootButton;
    private TextView console, outputSummary, outputToggle;
    private ScrollView consoleScroll;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        Window w = getWindow();
        w.setStatusBarColor(BG);
        w.setNavigationBarColor(BG);
        buildUi();
        bootRequested = ACTION_BOOT.equals(getIntent().getAction());
        startup();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (ACTION_BOOT.equals(intent.getAction())) {
            if (suFlags != null && !busy) confirmBoot();
            else bootRequested = true;
        }
    }

    // ---------------------------------------------------------------- layout

    private int dp(float v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private GradientDrawable rounded(int fill, float radius) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(dp(radius));
        return d;
    }

    private RippleDrawable ripple(int fill, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(0x33C0CAF5), rounded(fill, radius),
                rounded(Color.WHITE, radius));
    }

    private TextView text(String s, float sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        return t;
    }

    private LinearLayout.LayoutParams fill(int top) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2);
        p.topMargin = dp(top);
        return p;
    }

    private LinearLayout card() {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setBackground(rounded(CARD, 20));
        c.setClipToOutline(true);
        return c;
    }

    private void buildUi() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(BG);
        scroll.setFitsSystemWindows(true);
        scroll.setVerticalScrollBarEnabled(false);
        page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(18), dp(20), dp(18), dp(32));
        scroll.addView(page);

        page.addView(text("ELITa", 34, FG, true));
        page.addView(text("Galaxy S25+ · Android and Arch Linux", 14, DIM, false));

        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setIndeterminate(true);
        progress.setIndeterminateTintList(ColorStateList.valueOf(ACCENT));
        progress.setVisibility(View.INVISIBLE);
        page.addView(progress, fill(6));

        buildHero();
        buildDetails();

        section("Boot images");
        LinearLayout images = card();
        action(images, "Check images", "Reads every image a switch would write, writes nothing",
                v -> run(null, "check"));
        action(images, "Back up boot images", "Saves boot, vendor_boot and dtbo as they are now",
                v -> run(null, "backup"));
        action(images, "Restore a backup", "Puts a saved boot chain back",
                v -> chooseBackup());
        action(images, "Install an Arch image file",
                "Replaces Arch's boot, vendor_boot or dtbo image; the old one stays as .prev",
                v -> chooseSlot());
        page.addView(images, fill(8));

        section("Arch storage");
        LinearLayout storage = card();
        mountTitle = action(storage, "Mount Arch storage", "At /mnt/pmosroot, for file managers and shells",
                v -> toggleMount());
        action(storage, "Boot log", "The last Arch boot's journal", v -> run(null, "bootlog"));
        action(storage, "Previous boot log", "The boot before that", v -> run(null, "bootlog", "prev"));
        action(storage, "Clear failed boots", "Resets the counter that sends failed boots back to Android",
                v -> run(null, "reset-fails"));
        page.addView(storage, fill(8));

        section("Phone");
        LinearLayout phone = card();
        action(phone, "Refresh", "Reads everything above again", v -> refresh());
        action(phone, "Reboot", "Restarts Android", v -> confirm("Reboot the phone?", "", "Reboot",
                () -> run(null, "reboot")));
        page.addView(phone, fill(8));

        buildOutput();
        setContentView(scroll);
        setBusy(true);
    }

    /** What boots next, the Arch side's kernel and storage, and the big button. */
    private void buildHero() {
        LinearLayout hero = card();
        hero.setPadding(dp(20), dp(18), dp(20), dp(20));

        hero.addView(text("NEXT BOOT", 12, DIM, true));
        LinearLayout state = new LinearLayout(this);
        state.setGravity(Gravity.CENTER_VERTICAL);
        stateDot = new View(this);
        GradientDrawable dot = new GradientDrawable();
        dot.setShape(GradientDrawable.OVAL);
        dot.setColor(DIM);
        stateDot.setBackground(dot);
        LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(12), dp(12));
        dotLp.rightMargin = dp(10);
        state.addView(stateDot, dotLp);
        stateText = text("Reading ...", 26, FG, true);
        state.addView(stateText);
        hero.addView(state, fill(4));

        kernelText = text("", 13, DIM, false);
        hero.addView(kernelText, fill(10));

        storageBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        storageBar.setMax(1000);
        storageBar.setProgressTintList(ColorStateList.valueOf(ACCENT));
        storageBar.setProgressBackgroundTintList(ColorStateList.valueOf(LINE));
        hero.addView(storageBar, fill(14));
        storageText = text("", 13, DIM, false);
        hero.addView(storageText, fill(2));

        bootButton = text("Boot Arch", 18, BG, true);
        bootButton.setGravity(Gravity.CENTER);
        bootButton.setMinHeight(dp(60));
        bootButton.setBackground(ripple(ACCENT, 16));
        bootButton.setOnClickListener(v -> confirmBoot());
        actions.add(bootButton);
        hero.addView(bootButton, fill(18));

        hintText = text("Backs up Android's boot images first. To come back: Settings → System → "
                + "Restart into Android on the Arch side.", 12, DIM, false);
        hero.addView(hintText, fill(10));
        page.addView(hero, fill(10));
    }

    private void buildDetails() {
        section("Details");
        LinearLayout c = card();
        c.setPadding(dp(18), dp(8), dp(18), dp(8));
        detail(c, "Device", "model");
        detail(c, "Android kernel", "kernel");
        detail(c, "Failed Arch boots", "fails");
        detail(c, "Way back to Android", "return_images");
        detail(c, "Backups", "backups");
        page.addView(c, fill(8));
    }

    private void detail(LinearLayout card, String label, String key) {
        LinearLayout r = new LinearLayout(this);
        r.setPadding(0, dp(9), 0, dp(9));
        r.addView(text(label, 14, DIM, false), new LinearLayout.LayoutParams(0, -2, 1));
        TextView v = text("...", 14, FG, false);
        v.setGravity(Gravity.END);
        r.addView(v, new LinearLayout.LayoutParams(0, -2, 1.3f));
        rows.put(key, v);
        card.addView(r);
    }

    /** A tappable row in a card; returns its title so it can be renamed. */
    private TextView action(LinearLayout card, String title, String detail, View.OnClickListener click) {
        if (card.getChildCount() > 0) {
            View rule = new View(this);
            rule.setBackgroundColor(LINE);
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, Math.max(1, dp(0.7f)));
            p.leftMargin = dp(18);
            card.addView(rule, p);
        }
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.VERTICAL);
        r.setPadding(dp(18), dp(13), dp(18), dp(13));
        r.setBackground(new RippleDrawable(ColorStateList.valueOf(0x22C0CAF5), null,
                new ColorDrawable(Color.WHITE)));
        TextView t = text(title, 16, FG, true);
        r.addView(t);
        r.addView(text(detail, 13, DIM, false), fill(2));
        r.setOnClickListener(click);
        actions.add(r);
        card.addView(r, new LinearLayout.LayoutParams(-1, -2));
        return t;
    }

    private void section(String name) {
        TextView t = text(name.toUpperCase(), 12, DIM, true);
        t.setLetterSpacing(0.08f);
        t.setPadding(dp(6), dp(26), 0, 0);
        page.addView(t);
    }

    /** The script's output: a summary line, opened to the full log on demand. */
    private void buildOutput() {
        section("Output");
        LinearLayout c = card();
        LinearLayout head = new LinearLayout(this);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(dp(18), dp(14), dp(18), dp(14));
        head.setBackground(new RippleDrawable(ColorStateList.valueOf(0x22C0CAF5), null,
                new ColorDrawable(Color.WHITE)));
        outputSummary = text("Nothing yet", 13, DIM, false);
        outputSummary.setTypeface(Typeface.MONOSPACE);
        outputSummary.setSingleLine(true);
        outputSummary.setEllipsize(TextUtils.TruncateAt.END);
        head.addView(outputSummary, new LinearLayout.LayoutParams(0, -2, 1));
        outputToggle = text("Show", 14, ACCENT, true);
        outputToggle.setPadding(dp(12), 0, 0, 0);
        head.addView(outputToggle);
        head.setOnClickListener(v -> showOutput(consoleScroll.getVisibility() != View.VISIBLE));
        c.addView(head);

        console = text("", 11.5f, FG, false);
        console.setTypeface(Typeface.MONOSPACE);
        console.setTextIsSelectable(true);
        console.setPadding(dp(16), dp(4), dp(16), dp(16));
        consoleScroll = new ScrollView(this);
        consoleScroll.addView(console);
        // the page scrolls too; let the output keep its own drags
        consoleScroll.setOnTouchListener((v, e) -> {
            v.getParent().requestDisallowInterceptTouchEvent(true);
            return false;
        });
        consoleScroll.setVisibility(View.GONE);
        c.addView(consoleScroll, new LinearLayout.LayoutParams(-1, dp(300)));
        page.addView(c, fill(8));
    }

    private void showOutput(boolean on) {
        consoleScroll.setVisibility(on ? View.VISIBLE : View.GONE);
        outputToggle.setText(on ? "Hide" : "Show");
    }

    private void setBusy(boolean on) {
        busy = on;
        for (View v : actions) {
            v.setEnabled(!on);
            v.setAlpha(on ? 0.45f : 1f);
        }
        progress.setVisibility(on ? View.VISIBLE : View.INVISIBLE);
        // a flash must not race the screen timeout and a sleepy user
        if (on) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (!on) updateBootButton();
    }

    private void log(String line) {
        console.append(line + "\n");
        if (!line.isEmpty()) {
            outputSummary.setText(line);
            boolean bad = line.startsWith("ERROR") || line.startsWith("Failed");
            outputSummary.setTextColor(bad ? BAD : DIM);
            if (bad) showOutput(true);
        }
        // not fullScroll: it moves focus, and the whole page jumps down with it
        consoleScroll.post(() -> consoleScroll.scrollTo(0, console.getHeight()));
    }

    private AlertDialog.Builder dialog() {
        return new AlertDialog.Builder(this, android.R.style.Theme_Material_Dialog_Alert);
    }

    // ------------------------------------------------------------------ root

    private static int exec(List<String> cmd, Consumer<String> out) {
        try {
            Process p = new ProcessBuilder(cmd).redirectErrorStream(true).start();
            p.getOutputStream().close();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                for (String s; (s = r.readLine()) != null; ) out.accept(s);
            }
            return p.waitFor();
        } catch (IOException | InterruptedException e) {
            out.accept(e.toString());
            return -1;
        }
    }

    private static boolean isRoot(List<String> su) {
        StringBuilder b = new StringBuilder();
        List<String> c = new ArrayList<>(su);
        c.add("-c");
        c.add("id -u");
        return exec(c, b::append) == 0 && b.toString().trim().equals("0");
    }

    /** su with the global mount namespace if it can, so a mount outlives the command. */
    private void startup() {
        new Thread(() -> {
            List<String> su = new ArrayList<>(List.of("su", "--mount-master"));
            if (!isRoot(su)) su = new ArrayList<>(List.of("su"));
            if (!isRoot(su)) {
                ui.post(() -> {
                    setBusy(false);
                    for (View v : actions) {
                        v.setEnabled(false);
                        v.setAlpha(0.45f);
                    }
                    stateText.setText("No root");
                    setDot(BAD);
                    log("No root. Grant root to ELITa Manager in ReSukiSU, then open it again.");
                    dialog().setTitle("Root is needed")
                            .setMessage("Grant root to ELITa Manager in ReSukiSU, then open this app again.")
                            .setPositiveButton("OK", null).show();
                });
                return;
            }
            String flags = String.join(" ", su);
            String err = installBackend(flags);
            ui.post(() -> {
                if (err != null) {
                    setBusy(false);
                    log("ERROR: cannot install the backend: " + err);
                    return;
                }
                suFlags = flags;
                refresh();
            });
        }).start();
    }

    /** Backend goes where root can run it and uninstalling the app leaves the backups. */
    private String installBackend(String su) {
        try {
            File dir = new File(getCacheDir(), "bin");
            dir.mkdirs();
            for (String name : new String[] {"pa2qctl.sh", "loopcfg"}) {
                try (InputStream in = getAssets().open(name);
                     OutputStream o = new FileOutputStream(new File(dir, name))) {
                    in.transferTo(o);
                }
            }
            String d = dir.getAbsolutePath();
            StringBuilder out = new StringBuilder();
            int rc = exec(suCmd(su, "mkdir -p " + DATA + "/bin && cp " + d + "/pa2qctl.sh " + d
                    + "/loopcfg " + DATA + "/bin/ && chmod 700 " + DATA + "/bin/*"), out::append);
            return rc == 0 ? null : out.toString();
        } catch (IOException e) {
            return e.toString();
        }
    }

    private static List<String> suCmd(String su, String script) {
        List<String> c = new ArrayList<>(List.of(su.split(" ")));
        c.add("-c");
        c.add(script);
        return c;
    }

    private static String quote(String s) {
        return "'" + s.replace("'", "'\\''") + "'";
    }

    /** One command at a time; done may be null. Refreshes the page afterwards. */
    private void run(Consumer<Integer> done, String... args) {
        if (busy || suFlags == null) return;
        setBusy(true);
        showOutput(true);
        StringBuilder script = new StringBuilder("sh " + CTL);
        for (String a : args) script.append(' ').append(quote(a));
        log("$ " + String.join(" ", args));
        new Thread(() -> {
            int rc = exec(suCmd(suFlags, script.toString()), s -> ui.post(() -> log(s)));
            ui.post(() -> {
                if (rc != 0) log("Failed (exit " + rc + ")");
                setBusy(false);
                if (done != null) done.accept(rc);
                else refresh();
            });
        }).start();
    }

    private void refresh() {
        if (suFlags == null) return;
        busy = false;
        setBusy(true);
        status.clear();
        new Thread(() -> {
            StringBuilder err = new StringBuilder();
            int rc = exec(suCmd(suFlags, "sh " + CTL + " status"), s -> {
                int i = s.indexOf('=');
                if (i > 0 && !s.startsWith("ERROR")) status.put(s.substring(0, i), s.substring(i + 1));
                else err.append(s).append('\n');
            });
            ui.post(() -> {
                if (rc != 0 && err.length() > 0) log(err.toString().trim());
                showStatus();
                setBusy(false);
                if (bootRequested) {
                    bootRequested = false;
                    confirmBoot();
                }
            });
        }).start();
    }

    private void setDot(int color) {
        ((GradientDrawable) stateDot.getBackground()).setColor(color);
    }

    private void showStatus() {
        for (Map.Entry<String, TextView> e : rows.entrySet()) {
            String v = status.get(e.getKey());
            e.getValue().setText(v == null || v.isEmpty() ? "-" : v);
            e.getValue().setTextColor(FG);
        }
        String chain = status.getOrDefault("chain", "");
        switch (chain) {
            case "android" -> { stateText.setText("Android"); setDot(OK); }
            case "pmos" -> { stateText.setText("Arch Linux"); setDot(ACCENT); }
            case "mixed" -> { stateText.setText("Mixed boot chain"); setDot(BAD); }
            case "unknown" -> { stateText.setText("Arch images missing"); setDot(WARN); }
            default -> { stateText.setText("Unknown"); setDot(DIM); }
        }
        String k = status.get("pmos_kernel");
        kernelText.setText(k == null ? "Arch kernel not found" : "Arch kernel  " + k);

        // "86.2 GB free of 123.7 GB"
        Matcher m = Pattern.compile("([0-9.]+) GB free of ([0-9.]+) GB")
                .matcher(status.getOrDefault("rootfs", ""));
        if (m.find()) {
            double free = Double.parseDouble(m.group(1)), total = Double.parseDouble(m.group(2));
            storageBar.setProgress(total > 0 ? (int) Math.round((total - free) / total * 1000) : 0);
            storageText.setText(String.format("Arch storage  %.1f GB free of %.1f GB", free, total));
        } else {
            storageBar.setProgress(0);
            storageText.setText("Arch storage unreadable");
        }

        TextView fails = rows.get("fails");
        if (!"0".equals(status.getOrDefault("fails", "0"))) fails.setTextColor(WARN);
        TextView back = rows.get("return_images");
        boolean ready = "yes".equals(status.get("return_images"));
        back.setText(ready ? "Ready" : "Made on the first switch");
        TextView b = rows.get("backups");
        String n = status.getOrDefault("backups", "0"), latest = status.getOrDefault("latest_backup", "");
        b.setText("0".equals(n) ? "None yet" : n + (latest.isEmpty() ? "" : " · latest " + prettyStamp(latest)));
        mountTitle.setText("yes".equals(status.get("mounted")) ? "Unmount Arch storage" : "Mount Arch storage");
        updateBootButton();
    }

    /** 20261105-230638 -> 2026-11-05 23:06 */
    private static String prettyStamp(String s) {
        if (!s.matches("\\d{8}-\\d{6}")) return s;
        return s.substring(0, 4) + "-" + s.substring(4, 6) + "-" + s.substring(6, 8) + " "
                + s.substring(9, 11) + ":" + s.substring(11, 13);
    }

    private void updateBootButton() {
        if (bootButton == null) return;
        String chain = status.getOrDefault("chain", "");
        boolean can = "android".equals(chain) || "pmos".equals(chain);
        bootButton.setText("pmos".equals(chain) ? "Reboot into Arch" : "Boot Arch");
        if (!busy) {
            bootButton.setEnabled(can && suFlags != null);
            bootButton.setAlpha(can && suFlags != null ? 1f : 0.45f);
        }
        hintText.setText("mixed".equals(chain)
                ? "The boot partitions are half Android, half Arch. Restore a backup before switching."
                : "pmos".equals(chain)
                ? "Arch's boot images are already written; this only reboots."
                : "Backs up Android's boot images first. To come back: Settings → System → "
                        + "Restart into Android on the Arch side.");
    }

    // --------------------------------------------------------------- actions

    private void confirm(String title, String message, String yes, Runnable action) {
        dialog().setTitle(title).setMessage(message)
                .setPositiveButton(yes, (d, w) -> action.run())
                .setNegativeButton("Cancel", null).show();
    }

    private void confirmBoot() {
        String chain = status.getOrDefault("chain", "");
        if (!"android".equals(chain) && !"pmos".equals(chain)) {
            dialog().setTitle("Cannot boot Arch")
                    .setMessage("mixed".equals(chain)
                            ? "The boot partitions are half Android, half Arch. Restore a backup first."
                            : "Arch's boot images could not be read. See Output.")
                    .setPositiveButton("OK", null).show();
            return;
        }
        if ("pmos".equals(chain)) {
            confirm("Reboot into Arch?", "Arch's boot images are already in place. Save your work first.",
                    "Reboot", () -> run(null, "switch"));
            return;
        }
        confirm("Boot Arch?",
                "Backs up Android's boot images, writes Arch's, checks them and reboots now. "
                        + "Save your work first.\n\n"
                        + "To come back: Settings → System → Restart into Android on the Arch side, "
                        + "or hold Volume Up during boot.",
                "Boot Arch", () -> run(null, "switch"));
    }

    private void toggleMount() {
        run(null, "yes".equals(status.get("mounted")) ? "umount" : "mount");
    }

    private void chooseBackup() {
        List<String> names = new ArrayList<>();
        setBusy(true);
        new Thread(() -> {
            exec(suCmd(suFlags, "sh " + CTL + " backups"), names::add);
            ui.post(() -> {
                setBusy(false);
                if (names.isEmpty()) {
                    log("No backups yet.");
                    return;
                }
                String[] shown = new String[names.size()];
                for (int i = 0; i < shown.length; i++) shown[i] = prettyStamp(names.get(i));
                dialog().setTitle("Restore which backup?")
                        .setItems(shown, (d, i) -> confirm(
                                "Restore " + shown[i] + "?",
                                "Overwrites boot, vendor_boot and dtbo with this backup. "
                                        + "It takes effect on the next reboot.",
                                "Restore", () -> run(null, "restore", names.get(i))))
                        .setNegativeButton("Cancel", null).show();
            });
        }).start();
    }

    private void chooseSlot() {
        String[] slots = {"boot", "vendor_boot", "dtbo"};
        dialog().setTitle("Which Arch image?")
                .setItems(slots, (d, i) -> {
                    pickedSlot = slots[i];
                    Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    pick.addCategory(Intent.CATEGORY_OPENABLE);
                    pick.setType("*/*");
                    startActivityForResult(pick, PICK_IMAGE);
                })
                .setNegativeButton("Cancel", null).show();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_IMAGE || result != RESULT_OK || data == null) return;
        Uri uri = data.getData();
        String slot = pickedSlot;
        File tmp = new File(getCacheDir(), "picked.img");
        setBusy(true);
        showOutput(true);
        log("Reading the picked file ...");
        new Thread(() -> {
            try (InputStream in = getContentResolver().openInputStream(uri);
                 OutputStream o = new FileOutputStream(tmp)) {
                in.transferTo(o);
            } catch (IOException | NullPointerException e) {
                ui.post(() -> {
                    log("Failed: cannot read it: " + e);
                    setBusy(false);
                });
                return;
            }
            ui.post(() -> {
                setBusy(false);
                run(rc -> {
                    tmp.delete();
                    refresh();
                }, "install", slot, tmp.getAbsolutePath());
            });
        }).start();
    }
}
