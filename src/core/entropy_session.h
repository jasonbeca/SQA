#pragma once
#include "context.h"
#include <map>
#include <memory>
#include <vector>
namespace sqa {
// Own the patch bytes so saved entropy state never points into a temporary NAL.
// Copies share immutable input and independently retain engine/context state.
class EntropySession {
    std::shared_ptr<const std::vector<std::uint8_t>> data_;
    ArithmeticDecoder engine_;
    bool maec_;
    unsigned pictureType_;
    std::map<unsigned,ProbabilityContext> contexts_;
public:
    EntropySession(std::span<const std::uint8_t> bytes,bool maec,unsigned pictureType)
        :data_(std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(),bytes.end())),engine_(*data_),maec_(maec),pictureType_(pictureType) {
        if(pictureType<1 || pictureType>3)throw std::invalid_argument("Invalid entropy picture type");
    }
    std::size_t consumedBits()const{return engine_.consumedBits();}
    std::size_t contextCount()const{return contexts_.size();}
    bool adaptive(unsigned index) {
        auto [it,inserted]=contexts_.try_emplace(index,maec_,pictureType_);
        try{return decodeContext(engine_,it->second);}
        catch(...){if(inserted)contexts_.erase(it);throw;}
    }
    bool bypass(){return engine_.bypass();}
    bool weighted(unsigned first,unsigned second) {
        if(first==second)throw std::invalid_argument("Weighted context identities must differ");
        auto [a,insertedA]=contexts_.try_emplace(first,maec_,pictureType_);
        auto [b,insertedB]=contexts_.try_emplace(second,maec_,pictureType_);
        try{return decodeWeightedContext(engine_,a->second,b->second);}
        catch(...){if(insertedA)contexts_.erase(first);if(insertedB)contexts_.erase(second);throw;}
    }
    bool stuffing(){return engine_.stuffing();}
    std::uint32_t readRawBits(unsigned count){return engine_.readRawBits(count);}
    void reinitEngine(){engine_.reinit();}
};
// Independent public/private engines and context models; selecting a stream
// never reinitializes or copies either arithmetic state.
class EntropyRouter {
    EntropySession& public_;
    EntropySession* private_;
    bool selected_{};
    EntropySession& active()const{return selected_?*private_:public_;}
public:
    EntropyRouter(EntropySession& publicSession,EntropySession* privateSession=nullptr):public_(publicSession),private_(privateSession){}
    void selectPrivate(bool value){if(value && !private_)throw std::runtime_error("Private entropy data unavailable");selected_=value;}
    bool isPrivate()const{return selected_;}
    std::size_t consumedBits()const{return active().consumedBits();}
    bool adaptive(unsigned index){return active().adaptive(index);}
    bool bypass(){return active().bypass();}
    bool weighted(unsigned first,unsigned second){return active().weighted(first,second);}
    bool stuffing(){return active().stuffing();}
    std::uint32_t readRawBits(unsigned count){return active().readRawBits(count);}
    void reinitEngine(){active().reinitEngine();}
};
}
