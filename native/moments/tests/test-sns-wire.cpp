#include "sns_wire.h"
#include <cassert>
#include <iostream>
using namespace sns_wire;
template<class F> void rejects(F action){bool caught=false;try{action();}catch(const std::runtime_error&){caught=true;}assert(caught);}
int main(){
    const auto id=std::numeric_limits<uint64_t>::max();
    const auto fields=parse(integer(2,id)+bytes(3,"\xe4\xbd\xa0\xe5\xa5\xbd"));
    assert(one(fields,2,0)->integer==id);assert(one(fields,3,2)->bytes.size()==6);
    rejects([]{parse(std::string("\x80",1));});
    rejects([]{parse(std::string("\0",1));});
    rejects([]{parse(std::string("\x0b",1));});
    rejects([]{parse(std::string("\x0a\xff\xff\xff\xff\x7f",6));});
    rejects([]{parse(std::string("\x08\xff\xff\xff\xff\xff\xff\xff\xff\xff\x02",11));});
    rejects([]{one(parse(integer(1,1)+integer(1,2)),1,0);});
    rejects([]{one(parse(bytes(1,"value")),1,0);});
    rejects([]{one(parse(""),1,0);});
    assert(one(parse(""),1,0,false)==nullptr);
    std::cout<<"PASS uint64 precision, UTF-8 bytes, truncated/overflow input, wire types, scalar ambiguity, required fields\n";
}
