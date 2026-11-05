// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import com.google.gson.GsonBuilder;
import java.nio.file.*;
import java.util.*;

public class InspectDIG extends GhidraScript {
    public void run() throws Exception {
        Set<Function> functions = new LinkedHashSet<>();
        List<Object> refs = new ArrayList<>();
        for (int i=1; i<getScriptArgs().length; i++) {
            var address = toAddr(getScriptArgs()[i]);
            Function direct = getFunctionContaining(address);
            if (direct != null) functions.add(direct);
            for (Reference ref : currentProgram.getReferenceManager().getReferencesTo(address)) {
                var caller = getFunctionContaining(ref.getFromAddress());
                refs.add(Map.of("target",address.toString(),"from",ref.getFromAddress().toString(),"function",caller==null?"":caller.getEntryPoint().toString()));
                if (caller != null) functions.add(caller);
            }
        }
        var decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);
        List<Object> dossiers = new ArrayList<>();
        for (Function function : functions) {
            var result = decompiler.decompileFunction(function,60,monitor);
            dossiers.add(Map.of("address",function.getEntryPoint().toString(),"pseudocode",result.decompileCompleted()?result.getDecompiledFunction().getC():result.getErrorMessage()));
        }
        decompiler.dispose();
        Files.writeString(Path.of(getScriptArgs()[0]),new GsonBuilder().setPrettyPrinting().create().toJson(Map.of("refs",refs,"functions",dossiers)));
    }
}
