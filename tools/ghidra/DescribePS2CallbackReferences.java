// @category PS2Recomp
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
public class DescribePS2CallbackReferences extends GhidraScript {
 public void run() throws Exception {
  Address target=toAddr(Long.decode(getScriptArgs()[0]));
  ReferenceIterator refs=currentProgram.getReferenceManager().getReferencesTo(target);
  while(refs.hasNext()) {
   Reference r=refs.next();Address source=r.getFromAddress();Function f=getFunctionContaining(source);
   println("REF "+source+" type="+r.getReferenceType()+" owner="+(f==null?"data":f.getEntryPoint()));
   for(long delta=-12;delta<=16;delta+=4) { Instruction i=getInstructionAt(source.add(delta));if(i!=null)println(i.getAddress()+" "+i); }
  }
 }
}
