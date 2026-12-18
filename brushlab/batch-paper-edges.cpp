#define NOMINMAX
#include <windows.h>
#include "HorizontalPaper.h"
#include "OldPaper.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>

static void check(bool ok) {
    if (!ok) throw std::runtime_error("paper sample, cursor or read count differs");
}

int main() {
    try {
        std::array<uint8_t, 400> oldPixels{}, newPixels{};
        uint64_t cases=0, samples=0;
        for (unsigned phase=0; phase<400; ++phase) {
            for (uint32_t strength : {0u, 86u, 1024u, 65535u, 0xfffffffdu}) {
                for (bool invert : {false, true}) {
                    BrushRowOld::Texture original;
                    BrushRow::Texture candidate;
                    original.width.Init(200);candidate.width.Init(200);
                    original.du=candidate.du=uint64_t(5)<<31;
                    original.u=candidate.u=(uint64_t(phase/2)<<32)|(uint64_t(phase%2)<<31);
                    original.strength=candidate.strength=strength;
                    original.invert=candidate.invert=invert;
                    original.fixedRowOffset=candidate.fixedRowOffset=200;
                    for (unsigned j=0; j<400; ++j) oldPixels[j]=newPixels[j]=uint8_t(37*j+phase);
                    original.pixels=oldPixels.data();candidate.pixels=newPixels.data();
                    LookupOld::HorizontalPaperLoop<true> before(original);
                    BrushLabLookup::HorizontalPaperLoop<true> after(candidate);
                    for (unsigned group=0; group<7; ++group) {
                        for (unsigned j=0; j<16; ++j) {
                            const unsigned x=16*group+j;
                            const uint32_t coverage=(x+phase)%3==0?0:1+(32443*x+phase)%32768;
                            if (coverage) {
                                check(before.Apply(coverage)==after.ApplyInBatch(coverage,j));
                                ++samples;
                            }
                            // Change the next paper texel after the current output.
                            // Later reads must see the mutation.
                            const unsigned next=200+((before.phase+5)%400)/2;
                            oldPixels[next]^=uint8_t(phase+x);newPixels[next]^=uint8_t(phase+x);
                            before.Next();
                        }
                        after.AdvanceBatch();
                        check(before.phase==after.phase && before.pixelReads==after.pixelReads);
                        const auto u=(group*213u+phase)%32769;
                        check(before.Apply(u)==after.Apply(u));
                        before.Next();after.Next();
                        check(before.phase==after.phase && before.pixelReads==after.pixelReads);
                    }
                    ++cases;
                }
            }
        }
        std::cout<<"{\"passed\":true,\"cases\":"<<cases<<",\"covered_samples\":"<<samples<<"}";
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what();return 1; }
}
