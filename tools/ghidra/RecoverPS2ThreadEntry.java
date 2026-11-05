// Recover an observed CreateThread entry from existing disassembly, without whole-program analysis.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.file.*;
import java.io.*;

public class RecoverPS2ThreadEntry extends GhidraScript {
 public void run() throws Exception {
  String[] args=getScriptArgs();long pc=Long.decode(args[0]);Address entry=toAddr(pc);
  JsonObject result=new JsonObject();result.addProperty("observed_thread_entry",pc);
  JsonArray refs=new JsonArray();ReferenceIterator it=currentProgram.getReferenceManager().getReferencesTo(entry);
  while(it.hasNext())refs.add(it.next().getFromAddress().toString());
  result.add("incoming_references",refs);
  if(refs.size()==0)throw new Exception("No original references to thread entry");
  disassemble(entry);Function f=getFunctionAt(entry);
  if(f==null)f=createFunction(entry,String.format("recovered_%08x",pc));
  if(f==null)throw new Exception("Cannot establish original thread function");
  CreateFunctionCmd.fixupFunctionBody(currentProgram,f,monitor);
  JsonArray ranges=new JsonArray();
  try(PrintWriter out=new PrintWriter(args[1])) {
   out.println("Name,Start,End,Size");
   for(AddressRange r:f.getBody().getAddressRanges()) {
    long lo=r.getMinAddress().getOffset(),hi=r.getMaxAddress().getOffset()+1;
    if(lo<pc || hi>0x156870L)throw new Exception("Thread body escapes observed original routine");
    for(long at=lo;at<hi;at+=4) {
     Instruction ins=getInstructionAt(toAddr(at));if(ins==null)throw new Exception("Unclassified bytes in thread body");
     if(ins.getFlowType().isComputed() && !ins.getFlowType().isTerminal())throw new Exception("Computed thread flow needs targeted recovery at "+ins.getAddress());
    }
    String name=r.contains(entry)?String.format("recovered_%08x",pc):String.format("entry_%08x",lo);
    out.printf("%s,0x%08X,0x%08X,%d%n",name,lo,hi,hi-lo);
    JsonObject range=new JsonObject();range.addProperty("start",lo);range.addProperty("end",hi);ranges.add(range);
   }
  }
  result.add("ranges",ranges);result.addProperty("bytes",f.getBody().getNumAddresses());
  Files.writeString(Path.of(args[2]),new GsonBuilder().setPrettyPrinting().create().toJson(result));
  println("Recovered thread routine "+entry+" bytes="+f.getBody().getNumAddresses());
 }
}
