// Export only Ghidra-disassembled function ranges, without extending pointer candidates into data.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.AddressRange;
import ghidra.program.model.address.AddressRangeIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import java.io.PrintWriter;
import java.nio.file.Path;
import java.nio.file.Files;

public class ExportPS2CodeRanges extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length != 1) throw new IllegalArgumentException("Expected output CSV path");
        int count = 0;
        Path output = Path.of(args[0]);
        if (Files.isDirectory(output)) output = output.resolve(currentProgram.getName() + ".csv");
        try (PrintWriter writer = new PrintWriter(output.toFile())) {
            writer.println("Name,Start,End,Size");
            FunctionIterator functions = currentProgram.getFunctionManager().getFunctions(true);
            while (functions.hasNext() && !monitor.isCancelled()) {
                Function function = functions.next();
                AddressRangeIterator ranges = function.getBody().getAddressRanges();
                while (ranges.hasNext()) {
                    AddressRange range = ranges.next();
                    if (currentProgram.getListing().getInstructionAt(range.getMinAddress()) == null) continue;
                    long start = range.getMinAddress().getOffset();
                    long end = range.getMaxAddress().getOffset() + 1;
                    String name = range.contains(function.getEntryPoint()) ? function.getName() : String.format("chunk_%08x", start);
                    writer.printf("%s,0x%08X,0x%08X,%d%n", name, start, end, end-start);
                    count++;
                }
            }
        }
        println("Exported " + count + " disassembled code ranges. Unclassified bytes excluded.");
    }
}
