import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.util.*;
public class Led extends GhidraScript {
    DecompInterface di;
    String dec(Function f) { DecompileResults r = di.decompileFunction(f, 90, monitor); return r.decompileCompleted() ? r.getDecompiledFunction().getC() : "(failed)"; }
    void show(long a, int max) { Function f = getFunctionAt(toAddr(a)); if (f == null) f = getFunctionContaining(toAddr(a));
        String c = f == null ? "(no function)" : dec(f); println("##### " + Long.toHexString(a) + "\n" + (c.length() > max ? c.substring(0, max) + "\n...[cut]" : c)); }
    void ptr(long a) throws Exception { long v = getInt(toAddr(a)) & 0xffffffffL; println(String.format("PTR %08x -> %08x", a, v)); }
    void callers(long a, String must) throws Exception {
        Function t = getFunctionAt(toAddr(a)); Set<Function> fs = new LinkedHashSet<>();
        for (Reference r : getReferencesTo(t.getEntryPoint())) { Function c = getFunctionContaining(r.getFromAddress()); if (c != null) fs.add(c); }
        println("##### callers of " + t.getName() + ": " + fs.size());
        for (Function c : fs) { StringBuilder sb = new StringBuilder();
            for (String l : dec(c).split("\n")) if (l.contains(t.getName() + "(") || (must != null && l.contains(must))) sb.append("   ").append(l.trim()).append("\n");
            println("in " + c.getName() + " @ " + c.getEntryPoint() + "\n" + sb); }
    }
    public void run() throws Exception {
        di = new DecompInterface(); di.openProgram(currentProgram);
        ptr(0x402028bcL); ptr(0x4020e15cL);
        show(0x4020a254L, 20000);
        disassemble(toAddr(0x40100464L)); createFunction(toAddr(0x40100464L), null); show(0x40100464L, 3000);
        show(0x4020d23cL, 4000);
        show(0x40250244L, 1500);
        callers(0x4020a254L, null);
    }
}
