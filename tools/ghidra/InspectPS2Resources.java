// Export string references and decompilation for the disc and overlay loaders.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import com.google.gson.GsonBuilder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.*;

public class InspectPS2Resources extends GhidraScript {
    private final Set<Function> functions = new LinkedHashSet<>();
    private void follow(Address address, int depth, Set<Address> visited) {
        if (depth < 0 || !visited.add(address)) return;
        for (Reference ref : currentProgram.getReferenceManager().getReferencesTo(address)) {
            Function function = currentProgram.getFunctionManager().getFunctionContaining(ref.getFromAddress());
            if (function != null) functions.add(function);
            else follow(ref.getFromAddress(), depth-1, visited);
        }
    }
    public void run() throws Exception {
        List<Object> strings = new ArrayList<>();
        DataIterator values = currentProgram.getListing().getDefinedData(true);
        while (values.hasNext()) {
            Data data = values.next();
            if (!data.hasStringValue()) continue;
            String text = String.valueOf(data.getValue());
            String lower = text.toLowerCase(Locale.ROOT);
            if (!(lower.contains(".dig") || lower.contains("minigame.bin") || lower.contains("kart.bin") || lower.contains(".dsi") || lower.contains("dfpop"))) continue;
            strings.add(Map.of("address", data.getAddress().toString(), "text", text));
            follow(data.getAddress(), 3, new HashSet<>());
        }
        List<Object> dossiers = new ArrayList<>();
        for (int i = 1; i < getScriptArgs().length; i++) {
            if (getScriptArgs()[i].startsWith("ref:")) {
                follow(toAddr(getScriptArgs()[i].substring(4)), 2, new HashSet<>());
                continue;
            }
            Function explicit = getFunctionAt(toAddr(getScriptArgs()[i]));
            if (explicit != null) functions.add(explicit);
        }
        DecompInterface decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);
        for (Function function : functions) {
            var result = decompiler.decompileFunction(function, 60, monitor);
            dossiers.add(Map.of("address", function.getEntryPoint().toString(), "name", function.getName(),
                "pseudocode", result.decompileCompleted() ? result.getDecompiledFunction().getC() : result.getErrorMessage()));
        }
        decompiler.dispose();
        Files.writeString(Path.of(getScriptArgs()[0]), new GsonBuilder().setPrettyPrinting().create().toJson(Map.of("strings", strings, "functions", dossiers)));
        println("Exported " + strings.size() + " resource strings and " + dossiers.size() + " function dossiers");
    }
}
