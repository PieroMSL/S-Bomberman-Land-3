// Directed recovery from verified bounded MIPS tables; never creates functions at case labels.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.file.*;
import java.io.*;

public class RecoverPS2SwitchBodies extends GhidraScript {
 public void run() throws Exception {
  String[] a=getScriptArgs(); JsonArray plan=JsonParser.parseString(Files.readString(Path.of(a[0]))).getAsJsonArray();
  JsonArray evidence=new JsonArray();
  try(PrintWriter csv=new PrintWriter(a[1])) {
   csv.println("Name,Start,End,Size"); csv.println("entry,0x00100008,0x001001C8,448");
   for(JsonElement e:plan) {
    JsonObject t=e.getAsJsonObject();long owner=t.get("owner").getAsLong(),site=t.get("branch").getAsLong();
    Function f=getFunctionAt(toAddr(owner));
    if(f==null)throw new Exception("No exact owner "+Long.toHexString(owner));
    Instruction jump=getInstructionAt(toAddr(site));
    if(jump==null || !jump.getFlowType().isComputed() || jump.getDelaySlotDepth()!=1)throw new Exception("Not a delayed computed jump");
    JsonObject row=t.deepCopy(); row.addProperty("old_bytes",f.getBody().getNumAddresses());
    for(JsonElement target:t.getAsJsonArray("targets")) {
     Address dest=toAddr(target.getAsLong());
     currentProgram.getReferenceManager().addMemoryReference(toAddr(site),dest,RefType.COMPUTED_JUMP,SourceType.USER_DEFINED,0);
     disassemble(dest);
     if(getInstructionAt(dest)==null)throw new Exception("Target not decoded "+dest);
    }
    disassemble(toAddr(t.get("default").getAsLong()));
    CreateFunctionCmd.fixupFunctionBody(currentProgram,f,monitor);
    row.addProperty("new_bytes",f.getBody().getNumAddresses());
    for(JsonElement target:t.getAsJsonArray("targets"))if(!f.getBody().contains(toAddr(target.getAsLong())))throw new Exception("Case outside recovered owner "+target);
    for(AddressRange range:f.getBody().getAddressRanges()) {
     long start=range.getMinAddress().getOffset(),end=range.getMaxAddress().getOffset()+1;
     for(long pc=start;pc<end;pc+=4)if(getInstructionAt(toAddr(pc))==null)throw new Exception("Unclassified bytes inside range "+Long.toHexString(pc));
     csv.printf("%s,0x%08X,0x%08X,%d%n",range.contains(f.getEntryPoint())?String.format("recovered_%08x",owner):String.format("entry_%08x",start),start,end,end-start);
    }
    evidence.add(row);
   }
  }
  Files.writeString(Path.of(a[2]),new GsonBuilder().setPrettyPrinting().create().toJson(evidence));
  println("Recovered "+evidence.size()+" bounded switch owners; cases remain internal entries.");
 }
}
