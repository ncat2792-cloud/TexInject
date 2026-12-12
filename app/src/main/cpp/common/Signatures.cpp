#include "Signatures.h"
#include "PyFunctionsAddress.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <array>
namespace script_host {
namespace {
using arm64_signature::Signature;
enum class Kind{Direct,Branch,Data,Verified};
struct Bytes{const uint8_t* data=nullptr;size_t size=0;};
struct Rule{uintptr_t key;Kind kind;Signature first,second,body;size_t branch,a,b,c,d,size,align;bool writable;Bytes bytes;};
struct Binding{uintptr_t key;uintptr_t* field;};
#include "Signatures.inc"
std::atomic<uintptr_t> published{0};
std::vector<uintptr_t> members;
std::vector<arm64_signature::CodeRange> codeRanges;
const uint8_t* at(const std::vector<arm64_signature::CodeRange>& ranges,uintptr_t address,size_t size){
    for(const auto& r:ranges)if(address>=r.address && address-r.address<=r.size && size<=r.size-(address-r.address))return r.data+address-r.address;
    return nullptr;
}
const uint8_t* readable(const Image& i,uintptr_t a,size_t n){const auto* p=at(i.code,a,n);return p?p:at(i.data,a,n);}

// 跨版本重定位放宽。
//
// 3.10.5.301327 与 3.10.35.303118 之间，Python 引擎区整体平移 +0x5FA78，
// 函数体逐条指令一致，但所有引用别的函数／数据的字段都变了：
//   B/BL 的 imm26（跨函数调用）、ADRP/ADR 的页偏移、CBZ/TBZ 的跳转距离、
//   LDR/STR/ADD 的 imm12（结构体字段偏移也跟着调过）。
// 这些位只表达「跳到哪／读哪个字段」，不表达函数在做什么；寄存器编号和
// opcode 才是特征。所以扫描锚点时把这些字段的 mask 清零，让同一套规则
// 同时吃得下两版，而不会因为一次平移就整套失效。
static uint32_t RelocMask(uint32_t w){
    if((w&0x7C000000U)==0x14000000U) return 0xFC000000U;   // B
    if((w&0x7C000000U)==0x94000000U) return 0xFC000000U;   // BL
    if((w&0x9F000000U)==0x90000000U) return 0x9F00001FU;   // ADRP（保留 Rd）
    if((w&0x9F000000U)==0x10000000U) return 0x9F00001FU;   // ADR
    if((w&0x7E000000U)==0x34000000U) return 0xFF00001FU;   // CBZ/CBNZ
    if((w&0x7E000000U)==0x36000000U) return 0xFFF8001FU;   // TBZ/TBNZ
    if((w&0xFFC00000U)==0xF9400000U) return 0xFFC003FFU;   // LDR x
    if((w&0xFFC00000U)==0xF9000000U) return 0xFFC003FFU;   // STR x
    if((w&0xFFC00000U)==0xB9400000U) return 0xFFC003FFU;   // LDR w
    if((w&0xFFC00000U)==0xB9000000U) return 0xFFC003FFU;   // STR w
    if((w&0xFFC00000U)==0xB9800000U) return 0xFFC003FFU;   // LDRSW
    if((w&0xFFC00000U)==0x39400000U) return 0xFFC003FFU;   // LDRB
    if((w&0xFFC00000U)==0x39000000U) return 0xFFC003FFU;   // STRB
    if((w&0xFFC00000U)==0x79400000U) return 0xFFC003FFU;   // LDRH
    if((w&0xFFC00000U)==0x79000000U) return 0xFFC003FFU;   // STRH
    if((w&0x7F000000U)==0x11000000U) return 0xFFC003FFU;   // ADD imm
    if((w&0x7F000000U)==0x51000000U) return 0xFFC003FFU;   // SUB imm
    if((w&0x7F800000U)==0x52800000U) return 0xFFE0001FU;   // MOVZ
    if((w&0x7F800000U)==0x72800000U) return 0xFFE0001FU;   // MOVK
    if((w&0x7F800000U)==0x12800000U) return 0xFFE0001FU;   // MOVN
    return 0xFFFFFFFFU;
}

// 扫描用的放宽副本。放在静态存储里：ScanIndex 建索引时按指针取指令，
// 源数据必须活到 Resolve 结束。
std::vector<std::vector<arm64_signature::Instruction>>& RelocPatterns(){
    static std::vector<std::vector<arm64_signature::Instruction>> store;
    return store;
}
Signature Relocate(const Signature& s){
    auto& store=RelocPatterns();
    store.emplace_back(s.instructions,s.instructions+s.count);
    auto& v=store.back();
    for(auto& in:v) in.mask &= RelocMask(in.value);
    Signature r;r.instructions=v.data();r.count=v.size();r.entry_delta=s.entry_delta;
    return r;
}

// 函数体校验。逐条比对，但允许重定位／位移字段不同；这类差异限制在
// body 的 2%（至少 2 条），超了就判失败 —— 只容忍版本间的字段微调，
// 不容忍「随便什么函数」。
bool bodyMatches(const Image& i,uintptr_t a,const Signature& s){
    if(!s.count)return true;
    const auto* p=at(i.code,a,s.count*4);if(!p)return false;
    size_t tolerance=s.count/50;if(tolerance<2)tolerance=2;
    size_t loose=0;
    for(size_t n=0;n<s.count;++n){
        uint32_t w;std::memcpy(&w,p+n*4,4);
        const uint32_t expected=s.instructions[n].value,mask=s.instructions[n].mask;
        if((w&mask)==expected)continue;
        const uint32_t relaxed=mask&RelocMask(expected);
        if(relaxed!=mask && (w&relaxed)==expected)continue;
        if(++loose>tolerance)return false;
    }
    return true;
}

bool matches(const Image& i,uintptr_t a,const Signature& s){
    if(!s.count)return true;
    const auto* p=at(i.code,a,s.count*4);if(!p)return false;
    for(size_t n=0;n<s.count;++n){uint32_t w;std::memcpy(&w,p+n*4,4);if((w&s.instructions[n].mask)!=s.instructions[n].value)return false;}
    return true;
}
bool reference(const Image& i,uintptr_t owner,size_t a,size_t b,uintptr_t* result){
    const auto* p=at(i.code,owner+a*4,4);const auto* q=at(i.code,owner+b*4,4);if(!p||!q)return false;
    uint32_t x,y;std::memcpy(&x,p,4);std::memcpy(&y,q,4);
    return arm64_signature::DecodeAdrpReference(owner+a*4,x,y,result);
}
}
bool Resolve(const Image& i,std::string* error){
    if(published.load())return published.load()==i.base;
    // 3.10.5.301327（build-id a494de85…）与 3.10.35.303118（81ad7470…）共用
    // 这套规则：两版的 Python 引擎区整体平移 +0x5FA78，函数体逐条核对一致，
    // 只有重定位字段和少量结构体字段偏移不同，靠 Relocate/bodyMatches 吸收。
    // 这里不再按 build-id 白名单拒绝：未收录的构建交给签名扫描自己判断
    // （每条都必须唯一命中，任何一条不唯一就整体失败），比硬编码一个 id 更耐用。
    if(!i.base){*error="no base";return false;}
    std::vector<Signature> patterns;for(const auto& r:rules){patterns.push_back(Relocate(r.first));if(r.second.count)patterns.push_back(Relocate(r.second));}
    arm64_signature::ScanIndex index;const bool indexed=index.Build(i.code.data(),i.code.size(),patterns.data(),patterns.size());
    std::vector<std::pair<uintptr_t,uintptr_t>> resolved;
    size_t pattern=0;
    for(const auto& r:rules){
        const auto hit=arm64_signature::Scan(i.code.data(),i.code.size(),patterns[pattern],indexed?&index:nullptr);
        const Signature second=r.second.count?patterns[pattern+1]:Signature{};
        pattern+=r.second.count?2:1;
        uintptr_t value=hit.address;
        bool valid=hit.status==arm64_signature::ScanStatus::Unique;
        if(valid && r.kind==Kind::Branch){
            const auto* p=at(i.code,value+r.branch*4,4);uint32_t w=0;if(p)std::memcpy(&w,p,4);
            const int64_t delta=int64_t(int32_t(w<<6)>>6)*4;
            valid=p && (w&0xfc000000U)==0x94000000U;
            value=uintptr_t(int64_t(value+r.branch*4)+delta);
        }
        if(valid && (r.kind==Kind::Data||r.kind==Kind::Verified)){
            valid=reference(i,hit.address,r.a,r.c,&value);
            if(valid && r.second.count){const auto other=arm64_signature::Scan(i.code.data(),i.code.size(),second,indexed?&index:nullptr);uintptr_t resolvedSecond=0;
                valid=other.status==arm64_signature::ScanStatus::Unique && reference(i,other.address,r.b,r.d,&resolvedSecond) && resolvedSecond==value;}
            valid=valid && value && !(value&(r.align-1)) && (r.writable?at(i.writable,value,r.size):readable(i,value,r.size));
            if(valid && r.bytes.size){const auto* p=readable(i,value,r.bytes.size);valid=p&&!std::memcmp(p,r.bytes.data,r.bytes.size);}
        }else valid=valid && !(value&3U) && at(i.code,value,4) && bodyMatches(i,value,r.body);
        if(!valid){*error="特征识别失败，key="+std::to_string(r.key);return false;}
        resolved.emplace_back(r.key,value);
    }
    std::vector<uintptr_t> accepted;
    for(const auto& b:bindings){auto it=std::find_if(resolved.begin(),resolved.end(),[&](auto p){return p.first==b.key;});if(it==resolved.end())return false;*b.field=it->second-i.base;accepted.push_back(it->second);}
    std::sort(accepted.begin(),accepted.end());members=std::move(accepted);codeRanges=i.code;
    published.store(i.base,std::memory_order_release);return true;
}
bool Ready() noexcept{return published.load(std::memory_order_acquire)!=0;}
uintptr_t Base() noexcept{return published.load(std::memory_order_acquire);}
bool CodeOffset(uintptr_t base,uintptr_t offset,size_t size,uintptr_t* result){
    if(!base||base!=Base()||offset>UINTPTR_MAX-base||!at(codeRanges,base+offset,size))return false;*result=base+offset;return true;
}
bool Member(uintptr_t base,uintptr_t address) noexcept{return base==Base()&&std::binary_search(members.begin(),members.end(),address);}
}
bool PyFunctionsAddress::ReadyFor(uintptr_t b) noexcept{return b&&b==script_host::Base();}
bool PyFunctionsAddress::IsResolvedAddress(uintptr_t b,uintptr_t a) noexcept{return script_host::Member(b,a);}
