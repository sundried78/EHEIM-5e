import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
public class Ctx extends GhidraScript {
    public void run() throws Exception {
        DecompInterface di = new DecompInterface(); di.openProgram(currentProgram);
        for (long a : new long[]{0x4020d23cL, 0x4021c8b0L, 0x4022f344L, 0x4022bd1cL, 0x4020b140L, 0x4022e2dcL, 0x4022b750L}) {
            Function f = getFunctionAt(toAddr(a));
            DecompileResults r = di.decompileFunction(f, 120, monitor);
            String[] L = r.decompileCompleted() ? r.getDecompiledFunction().getC().split("\n") : new String[]{"(failed)"};
            println("##### " + f.getName() + " lines " + L.length);
            boolean[] keep = new boolean[L.length];
            for (int i = 0; i < L.length; i++)
                if (L[i].contains("FUN_4020a254(") || L[i].contains("PTR_s_") || L[i].contains("0x10,") || L[i].contains("FUN_40100f0c("))
                    for (int j = Math.max(0, i - 3); j <= Math.min(L.length - 1, i + 2); j++) keep[j] = true;
            for (int i = 0; i < L.length; i++) if (keep[i]) println(String.format("%4d %s", i, L[i]));
        }
    }
}
