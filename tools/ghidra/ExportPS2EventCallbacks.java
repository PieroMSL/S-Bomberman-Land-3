// Export original callbacks queued by 0x137660 and consumed by 0x140098.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.lang.Register;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.file.*;
import java.util.*;

public class ExportPS2EventCallbacks extends GhidraScript {
 public void run() throws Exception {
  Map<Long,JsonObject> candidates=new TreeMap<>();
  ReferenceIterator callers=currentProgram.getReferenceManager().getReferencesTo(toAddr(0x137660));
  int calls=0, dynamic=0;
  while(callers.hasNext()) {
   Reference call=callers.next();if(!call.getReferenceType().isFlow())continue;
   calls++;Address site=call.getFromAddress();Function owner=getFunctionContaining(site);
   boolean found=false;
   // Include the delay slot, but stop at the last actual write to a0.
   for(long delta=4;delta>=-128;delta-=4) {
    Address at=site.add(delta);if(owner==null || !owner.getBody().contains(at))continue;
    Instruction instruction=getInstructionAt(at);if(instruction==null)continue;
    boolean writes=false;
    for(Object result:instruction.getResultObjects())
     if(result instanceof Register && ((Register)result).getName().equals("a0"))writes=true;
    if(!writes)continue;
    for(Reference ref:currentProgram.getReferenceManager().getReferencesFrom(at)) {
     long pc=ref.getToAddress().getOffset();
     if(ref.getReferenceType().isFlow() || pc<0x100000L || pc>=0x2ac840L || (pc&3)!=0 || getInstructionAt(toAddr(pc))==null)continue;
     JsonObject item=candidates.get(pc);
     if(item==null){item=new JsonObject();item.addProperty("entry",pc);item.add("candidate_setter_arguments",new JsonArray());candidates.put(pc,item);}
     JsonObject edge=new JsonObject();edge.addProperty("setter_site",site.getOffset());edge.addProperty("setter",0x137660);edge.addProperty("argument_site",at.getOffset());
     item.getAsJsonArray("candidate_setter_arguments").add(edge);found=true;
    }
    break;
   }
   if(!found)dynamic++;
  }
  Files.writeString(Path.of(getScriptArgs()[0]),new GsonBuilder().setPrettyPrinting().create().toJson(candidates.values()));
  if(!candidates.containsKey(0x2403b0L))throw new Exception("Observed event callback not recovered");
  println("Event calls="+calls+" constant callbacks="+candidates.size()+" dynamic or null arguments="+dynamic);
 }
}
