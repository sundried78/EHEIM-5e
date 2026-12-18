import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class PinUse extends GhidraScript {
    DecompInterface di;
    String dec(Function f) {
        DecompileResults r = di.decompileFunction(f, 90, monitor);
        return r.decompileCompleted() ? r.getDecompiledFunction().getC() : "(decompile failed)";
    }
    Function fn(long a) { return getFunctionAt(toAddr(a)); }
    void callLines(long target, String label) throws Exception {
        Function t = fn(target);
        println("##### calls to " + label + " (" + t.getName() + ")");
        Set<Function> seen = new LinkedHashSet<>();
        for (Reference r : getReferencesTo(t.getEntryPoint())) {
            Function c = getFunctionContaining(r.getFromAddress());
            if (c != null) seen.add(c);
        }
        for (Function c : seen) {
            StringBuilder sb = new StringBuilder();
            for (String l : dec(c).split("\n")) if (l.contains(t.getName() + "(")) sb.append("   ").append(l.trim()).append("\n");
            println("in " + c.getName() + " @ " + c.getEntryPoint() + "\n" + sb);
        }
    }
    void stringUsers(String s) throws Exception {
        Address a = find(null, s.getBytes());
        println("##### users of \"" + s + "\" at " + a);
        if (a == null) return;
        Set<Function> fs = new LinkedHashSet<>();
        for (Reference r : getReferencesTo(a)) { Function f = getFunctionContaining(r.getFromAddress()); if (f != null) fs.add(f); }
        // literal pools: references to a word holding the address
        byte[] w = new byte[]{(byte) a.getOffset(), (byte) (a.getOffset() >> 8), (byte) (a.getOffset() >> 16), (byte) (a.getOffset() >> 24)};
        Address p = currentProgram.getMinAddress();
        while ((p = find(p, w)) != null) {
            for (Reference r : getReferencesTo(p)) { Function f = getFunctionContaining(r.getFromAddress()); if (f != null) fs.add(f); }
            p = p.add(1);
        }
        for (Function f : fs) {
            String c = dec(f);
            println("FUNC " + f.getName() + " @ " + f.getEntryPoint() + " (" + c.length() + " chars)");
            println(c.length() > 6000 ? c.substring(0, 6000) + "\n...[cut]" : c);
        }
    }
    public void run() throws Exception {
        di = new DecompInterface(); di.openProgram(currentProgram);
        println("##### FUN_4020e18c (pin setup)"); println(dec(fn(0x4020e18cL)));
        callLines(0x40100ea0L, "digitalWrite");
        callLines(0x40100f0cL, "digitalRead");
        callLines(0x4023e04cL, "pin object setup A");
        callLines(0x4023e194L, "pin object setup B");
        callLines(0x4024cf5cL, "pin object setup C");
        stringUsers("LED Brightness = ");
        stringUsers("<br><br>Touch ");
        stringUsers("LED_Data : ");
    }
}
