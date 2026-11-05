// Recover only original unowned padded instruction pairs with incoming references.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.file.*;
import java.io.*;
public class RecoverPS2ThunkEntries extends GhidraScript {
 public void run() throws Exception {
  String[] a=getScriptArgs();JsonArray candidates=JsonParser.parseString(Files.readString(Path.of(a[0]))).getAsJsonArray(), accepted=new JsonArray();
  try(PrintWriter csv=new PrintWriter(a[1])) {
   csv.println("Name,Start,End,Size");
   for(JsonElement element:candidates) {
    JsonObject t=element.getAsJsonObject();long pc=t.get("entry").getAsLong();Address address=toAddr(pc);
    if(getFunctionContaining(address)!=null)continue;
    ReferenceIterator refs=currentProgram.getReferenceManager().getReferencesTo(address);
    JsonArray origins=new JsonArray();while(refs.hasNext()){Reference ref=refs.next();if(ref.isMemoryReference())origins.add(ref.getFromAddress().toString());}
    if(origins.size()==0)continue;
    JsonArray words=t.getAsJsonArray("words");
    if(Integer.toUnsignedLong(currentProgram.getMemory().getInt(address))!=words.get(0).getAsLong() || Integer.toUnsignedLong(currentProgram.getMemory().getInt(address.add(4)))!=words.get(1).getAsLong())throw new Exception("Original bytes disagree");
    disassemble(address);Instruction first=getInstructionAt(address),delay=getInstructionAt(address.add(4));
    if(first==null || delay==null || first.getDelaySlotDepth()!=1 || !delay.isInDelaySlot())throw new Exception("Invalid transfer/delay pair "+address);
    t.add("incoming_references",origins);t.addProperty("instruction",first.toString());t.addProperty("delay_slot",delay.toString());accepted.add(t);
    csv.printf("entry_%08x,0x%08X,0x%08X,8%n",pc,pc,pc+8);
   }
  }
  Files.writeString(Path.of(a[2]),new GsonBuilder().setPrettyPrinting().create().toJson(accepted));println("Recovered "+accepted.size()+" referenced original thunks, not invented functions.");
 }
}
