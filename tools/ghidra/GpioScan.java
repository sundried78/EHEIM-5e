// Finds functions that use the ESP8266 GPIO / IO-MUX registers, then decompiles their callers.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class GpioScan extends GhidraScript {
    boolean interesting(long v) {
        return (v >= 0x60000300L && v < 0x60000380L) || (v >= 0x60000800L && v < 0x60000850L)
            || (v >= 0x60000760L && v < 0x60000790L);
    }
    public void run() throws Exception {
        Memory mem = currentProgram.getMemory();
        Listing lst = currentProgram.getListing();
        ReferenceManager rm = currentProgram.getReferenceManager();
        Map<Function, Set<String>> users = new LinkedHashMap<>();
        for (MemoryBlock b : mem.getBlocks()) {
            if (!b.isInitialized()) continue;
            Address a = b.getStart();
            long n = b.getSize();
            for (long off = 0; off + 4 <= n; off += 4) {
                Address la = a.add(off);
                long v;
                try { v = mem.getInt(la) & 0xffffffffL; } catch (Exception e) { continue; }
                if (!interesting(v)) continue;
                for (Reference r : rm.getReferencesTo(la)) {
                    Function f = getFunctionContaining(r.getFromAddress());
                    if (f == null) continue;
                    users.computeIfAbsent(f, k -> new TreeSet<>()).add(String.format("%08x", v));
                }
            }
        }
        println("=== functions using GPIO registers: " + users.size());
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Set<Function> callers = new LinkedHashSet<>();
        for (Map.Entry<Function, Set<String>> e : users.entrySet()) {
            Function f = e.getKey();
            Set<Function> cs = f.getCallingFunctions(monitor);
            println(String.format("FUNC %s @ %s size %d regs %s callers %d", f.getName(), f.getEntryPoint(),
                f.getBody().getNumAddresses(), e.getValue(), cs.size()));
            DecompileResults r = di.decompileFunction(f, 60, monitor);
            if (r.decompileCompleted()) {
                String c = r.getDecompiledFunction().getC();
                println(c.length() > 2500 ? c.substring(0, 2500) + "\n...[cut]" : c);
            }
            if (cs.size() <= 80) callers.addAll(cs);
        }
        println("=== callers: " + callers.size());
        Set<String> names = new HashSet<>();
        for (Function f : users.keySet()) names.add(f.getName());
        for (Function c : callers) {
            DecompileResults r = di.decompileFunction(c, 60, monitor);
            if (!r.decompileCompleted()) continue;
            String[] lines = r.getDecompiledFunction().getC().split("\n");
            StringBuilder sb = new StringBuilder();
            for (String l : lines) for (String nm : names) if (l.contains(nm + "(")) { sb.append("   ").append(l.trim()).append("\n"); break; }
            if (sb.length() > 0) println("CALLER " + c.getName() + " @ " + c.getEntryPoint() + "\n" + sb);
        }
    }
}
