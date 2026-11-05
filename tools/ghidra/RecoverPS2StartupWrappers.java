// Recover referenced argument-loading tail wrappers, retaining the original delay slot.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.file.*;
import java.io.*;

public class RecoverPS2StartupWrappers extends GhidraScript {
 public void run() throws Exception {
  String[] a=getScriptArgs();
  JsonArray candidates=JsonParser.parseString(Files.readString(Path.of(a[0]))).getAsJsonArray();
  JsonArray accepted=new JsonArray();
  try(PrintWriter csv=new PrintWriter(a[1])) {
   csv.println("Name,Start,End,Size");
   for(JsonElement element:candidates) {
    JsonObject t=element.getAsJsonObject();long pc=t.get("entry").getAsLong();Address address=toAddr(pc);
    if(getFunctionContaining(address)!=null)continue;
    ReferenceIterator refs=currentProgram.getReferenceManager().getReferencesTo(address);
    JsonArray origins=new JsonArray();
    while(refs.hasNext()){Reference ref=refs.next();if(ref.isMemoryReference())origins.add(ref.getFromAddress().toString());}
    if(origins.size()==0)continue;
    JsonArray words=t.getAsJsonArray("words");
    for(int i=0;i<words.size();i++)
     if(Integer.toUnsignedLong(currentProgram.getMemory().getInt(address.add(i*4)))!=words.get(i).getAsLong())
      throw new Exception("Original bytes disagree at "+address);
    disassemble(address);
    Instruction prefix=getInstructionAt(address),jump=getInstructionAt(address.add(4)),delay=getInstructionAt(address.add(8));
    if(prefix==null || jump==null || jump.getDelaySlotDepth()!=1 || delay==null || !delay.isInDelaySlot())
     { println("Rejected wrapper "+address+" prefix="+prefix+" jump="+jump+" delay="+delay); continue; }
    t.add("incoming_references",origins);t.addProperty("instruction",jump.toString());t.addProperty("delay_slot",delay.toString());accepted.add(t);
    csv.printf("entry_%08x,0x%08X,0x%08X,12%n",pc,pc,pc+12);
   }
  }
  Files.writeString(Path.of(a[2]),new GsonBuilder().setPrettyPrinting().create().toJson(accepted));
  println("Recovered "+accepted.size()+" referenced original argument-loading wrappers.");
 }
}
