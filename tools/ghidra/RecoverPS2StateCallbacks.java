// Recover handlers whose original addresses are passed to the game's callback setters.
// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.file.*;
import java.io.*;
import java.util.*;

public class RecoverPS2StateCallbacks extends GhidraScript {
 public void run() throws Exception {
  String[] args=getScriptArgs();JsonArray input=JsonParser.parseString(Files.readString(Path.of(args[0]))).getAsJsonArray();
  JsonArray accepted=new JsonArray(),rejected=new JsonArray();Set<Long> owners=new HashSet<>();boolean required=false;long requiredPc=args.length>3?Long.decode(args[3]):0x235f40L;
  try(PrintWriter out=new PrintWriter(args[1])) {
   out.println("Name,Start,End,Size");
   for(JsonElement item:input) {
    JsonObject candidate=item.getAsJsonObject();long pc=candidate.get("entry").getAsLong();boolean confirmed=false;
    for(JsonElement edge:candidate.getAsJsonArray("candidate_setter_arguments")) {
     JsonObject site=edge.getAsJsonObject();
     if(site.has("table_address") &&
        Integer.toUnsignedLong(getInt(toAddr(site.get("argument_site").getAsLong()))) == pc &&
        getInstructionAt(toAddr(pc)) != null) confirmed=true;
     for(Reference ref:currentProgram.getReferenceManager().getReferencesFrom(toAddr(site.get("argument_site").getAsLong())))
      if(ref.getToAddress().equals(toAddr(pc)) && !ref.getReferenceType().isFlow())confirmed=true;
    }
    if(!confirmed){candidate.addProperty("reason","argument has no matching Ghidra data reference");rejected.add(candidate);continue;}
    Address entry=toAddr(pc);Function f=getFunctionContaining(entry);
    if(f==null) { disassemble(entry);f=createFunction(entry,String.format("recovered_%08x",pc)); }
    if(f==null){candidate.addProperty("reason","cannot establish referenced handler body");rejected.add(candidate);continue;}
    CreateFunctionCmd.fixupFunctionBody(currentProgram,f,monitor);
    if(!f.getBody().contains(entry) || f.getBody().getNumAddresses()>32768)throw new Exception("Unbounded callback body "+entry);
    for(AddressRange r:f.getBody().getAddressRanges())
     for(long at=r.getMinAddress().getOffset();at<=r.getMaxAddress().getOffset();at+=4)
      if(getInstructionAt(toAddr(at))==null)throw new Exception("Callback body contains unclassified bytes at "+Long.toHexString(at));
    candidate.addProperty("owner",f.getEntryPoint().getOffset());candidate.addProperty("bytes",f.getBody().getNumAddresses());accepted.add(candidate);
    if(pc==requiredPc)required=true;
    if(!owners.add(f.getEntryPoint().getOffset()))continue;
    for(AddressRange r:f.getBody().getAddressRanges()) {
     long lo=r.getMinAddress().getOffset(),hi=r.getMaxAddress().getOffset()+1;
     String name=r.contains(f.getEntryPoint())?String.format("recovered_%08x",f.getEntryPoint().getOffset()):String.format("entry_%08x",lo);
     out.printf("%s,0x%08X,0x%08X,%d%n",name,lo,hi,hi-lo);
    }
   }
  }
  JsonObject result=new JsonObject();result.add("accepted",accepted);result.add("rejected",rejected);
  Files.writeString(Path.of(args[2]),new GsonBuilder().setPrettyPrinting().create().toJson(result));
  if(!required)throw new Exception("Required observed handler was not confirmed: "+Long.toHexString(requiredPc));
  println("Recovered "+accepted.size()+" original callback destinations in "+owners.size()+" owners; rejected "+rejected.size());
 }
}
