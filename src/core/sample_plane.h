#pragma once
#include "privacy_map.h"
#include <cstdint>
#include <optional>
#include <algorithm>
#include <span>
#include <stdexcept>
#include <vector>
namespace sqa {
// A decoded-sample plane. Missing samples stay unavailable rather than being
// treated as black pixels. A new instance belongs to a new decode state/frame.
class SamplePlane {
    unsigned width_,height_,bitDepth_;
    std::vector<std::uint16_t> samples_;
    std::vector<bool> ready_;
    std::shared_ptr<PrivacyMap> privacy_;
    unsigned privacyScale_{1};
public:
    unsigned width()const{return width_;}
    unsigned height()const{return height_;}
    unsigned bitDepth()const{return bitDepth_;}
    const std::shared_ptr<PrivacyMap>& privacyMap()const{return privacy_;}
    std::optional<unsigned> interSample(unsigned x,unsigned y,unsigned consumerLevel)const {
        if(x>=width_ || y>=height_)return std::nullopt;
        const auto index=std::size_t(y)*width_+x;
        if(!ready_[index])return std::nullopt;
        // CModel com_mc_padding replaces inaccessible private reference
        // samples by the bit-depth midpoint before interpolation.
        if(consumerLevel==0 && privacy_ && privacy_->level(x*privacyScale_,y*privacyScale_))return 1u<<(bitDepth_-1);
        return samples_[index];
    }
    std::size_t readyCount()const{return std::count(ready_.begin(),ready_.end(),true);}
    bool complete()const{return std::all_of(ready_.begin(),ready_.end(),[](bool ready){return ready;});}
    std::span<const std::uint16_t> samples()const{return samples_;}
    std::span<std::uint16_t> mutableSamples(){return samples_;}
    SamplePlane(unsigned width,unsigned height,unsigned bitDepth,std::shared_ptr<PrivacyMap> privacy={},unsigned privacyScale=1):width_(width),height_(height),bitDepth_(bitDepth),privacy_(std::move(privacy)),privacyScale_(privacyScale) {
        if(!width || !height || width>16384 || height>16384 || bitDepth<8 || bitDepth>16)throw std::invalid_argument("Invalid decoded plane dimensions");
        samples_.resize(std::size_t(width)*height);ready_.resize(samples_.size());
    }
    std::optional<unsigned> sample(int x,int y)const {
        if(x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)return std::nullopt;
        if(privacy_ && !privacy_->allows(unsigned(x)*privacyScale_,unsigned(y)*privacyScale_))return std::nullopt;
        return decodedSample(x,y);
    }
    // Readiness/owner extraction is separate from prediction-neighbor access.
    // This never creates a value for a sample that was not actually published.
    std::optional<unsigned> decodedSample(int x,int y)const {
        if(x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)return std::nullopt;
        const auto index=std::size_t(y)*width_+unsigned(x);
        return ready_[index]?std::optional<unsigned>(samples_[index]):std::nullopt;
    }
    void setSample(unsigned x,unsigned y,unsigned value) {
        if(x>=width_ || y>=height_ || value>=(1u<<bitDepth_))throw std::invalid_argument("Invalid sample coordinates or value");
        const auto index=std::size_t(y)*width_+x;
        samples_[index]=std::uint16_t(value);ready_[index]=true;
    }
    void publish(unsigned x,unsigned y,unsigned width,unsigned height,std::span<const unsigned> samples) {
        if(!width || !height || x>=width_ || y>=height_ || width>width_-x || height>height_-y || samples.size()!=std::size_t(width)*height)throw std::invalid_argument("Invalid decoded sample block");
        // Validate the entire write before modifying sample availability.
        for(unsigned row=0;row<height;++row)for(unsigned col=0;col<width;++col) {
            if(samples[row*width+col]>=(1u<<bitDepth_))throw std::invalid_argument("Decoded sample outside bit-depth range");
            if(ready_[std::size_t(y+row)*width_+x+col])throw std::runtime_error("Decoded sample already published");
        }
        for(unsigned row=0;row<height;++row)for(unsigned col=0;col<width;++col) {
            const auto index=std::size_t(y+row)*width_+x+col;samples_[index]=std::uint16_t(samples[row*width+col]);ready_[index]=true;
        }
    }
};
}
