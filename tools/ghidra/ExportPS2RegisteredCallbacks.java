// Export code addresses referenced by the game's callback registration families.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.file.*;
import java.util.*;

public class ExportPS2RegisteredCallbacks extends GhidraScript {
 public void run() throws Exception {
  Map<Long,JsonObject> candidates=new TreeMap<>();
  // Scene constructors populate the same callback slot consumed at 0x149794.
  for(long setter:new long[]{0x1481c0L,0x1483a0L,0x148580L,0x1487a0L,0x1489c0L,
                            0x148be0L,0x148e00L,0x149010L,0x149410L,0x1499e0L,0x1499f0L}) {
   ReferenceIterator callers=currentProgram.getReferenceManager().getReferencesTo(toAddr(setter));
   while(callers.hasNext()) {
    Reference call=callers.next(); if(!call.getReferenceType().isFlow())continue;
    Address site=call.getFromAddress(); Function owner=getFunctionContaining(site);
    if(owner==null)continue;
    for(long delta=-48;delta<=4;delta+=4) {
     Address at=site.add(delta); if(!owner.getBody().contains(at))continue;
     Instruction instruction=getInstructionAt(at); if(instruction==null)continue;
     for(Reference ref:currentProgram.getReferenceManager().getReferencesFrom(at)) {
      long pc=ref.getToAddress().getOffset();
      if(ref.getReferenceType().isFlow() || pc<0x100000L || pc>=0x339800L || (pc&3)!=0)continue;
      if(getInstructionAt(ref.getToAddress())==null)continue;
      JsonObject item=candidates.get(pc);
      if(item==null){item=new JsonObject();item.addProperty("entry",pc);item.add("candidate_setter_arguments",new JsonArray());candidates.put(pc,item);}
      JsonObject edge=new JsonObject();edge.addProperty("setter_site",site.getOffset());edge.addProperty("setter",setter);edge.addProperty("argument_site",at.getOffset());
      item.getAsJsonArray("candidate_setter_arguments").add(edge);
     }
    }
   }
  }
  // 0x277abc dispatches through the table loaded by 0x277a98..0x277aa8.
  // Include sparse opcode entries through the last code-pointer block.
  for(long slot=0x2c69b0L;slot<0x2c6fd0L;slot+=4) {
   long pc=Integer.toUnsignedLong(getInt(toAddr(slot)));
   if(pc==0)continue;
   if(getInstructionAt(toAddr(pc))==null)throw new Exception("Invalid scene table target at "+toAddr(slot));
   JsonObject item=candidates.get(pc);
   if(item==null){item=new JsonObject();item.addProperty("entry",pc);item.add("candidate_setter_arguments",new JsonArray());candidates.put(pc,item);}
   JsonObject edge=new JsonObject();edge.addProperty("setter_site",0x277abcL);edge.addProperty("table_address",0x2c69b0L);edge.addProperty("argument_site",slot);
   item.getAsJsonArray("candidate_setter_arguments").add(edge);
  }
  Files.writeString(Path.of(getScriptArgs()[0]),new GsonBuilder().setPrettyPrinting().create().toJson(candidates.values()));
  if(!candidates.containsKey(0x199060L)||!candidates.containsKey(0x1c7760L)||!candidates.containsKey(0x26cad0L)||!candidates.containsKey(0x26d0d0L))
   throw new Exception("Observed scene callback not recovered");
  println("Referenced callback candidates: "+candidates.size());
 }
}
