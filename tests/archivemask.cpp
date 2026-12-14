#include "../src/archivemask.h"
#include <iostream>
#include <string_view>
#include <vector>
using Text=std::u32string_view;
// Independent, deliberately simple oracle for bounded inputs.
bool reference(Text p,Text t) {
    if(p.empty()) return t.empty();
    if(p.front()==U'*') return reference(p.substr(1),t) ||
        (!t.empty() && t.front()!=U'/' && reference(p,t.substr(1)));
    return !t.empty() && (p.front()==U'?' ? t.front()!=U'/' : p.front()==t.front())
        && reference(p.substr(1),t.substr(1));
}
std::vector<std::u32string> words(Text alphabet,int depth) {
    std::vector<std::u32string> out{U""};
    std::size_t start=0;
    while(depth--){
        const auto end=out.size();
        for(auto i=start;i<end;++i) for(auto c:alphabet) out.push_back(out[i]+c);
        start=end;
    }
    return out;
}
int main(){
    const auto paths=words(U"ab/*",4);
    unsigned count=0;
    for(const auto &p:words(U"ab/*?",4)) for(const auto &path:paths){
        Text t=path;
        if(p.find(U'/')==Text::npos) t.remove_prefix(t.rfind(U'/')+1);
        const bool expected=!p.empty() && !path.empty() && reference(p,t);
        if(archivemask::matches(p,path,[](auto a,auto b){return a==b;})!=expected){
            std::cerr<<"mismatch at "<<count<<'\n';return 1;
        }
        ++count;
    }
    auto fold=[](char32_t c){return (c>=U'A'&&c<=U'Z')||(c>=U'А'&&c<=U'Я')?c+32:c;};
    auto match=[&](Text p,Text t){return archivemask::matches(p,t,[&](auto a,auto b){return fold(a)==fold(b);});};
    if(!match(U"*.txt",U"A/Тест [1].TXT") || !match(U"а/?[1]",U"А/😀[1]") ||
       match(U"A/*",U"A/B/C") || !match(U"*.txt",U"*data.txt") ||
       match(U"/abc",U"abc") || match(U"a//b",U"a/b")) return 2;
    std::cout<<"MASK PASS: "<<count<<" oracle pairs + 6 targeted cases\n";
}
