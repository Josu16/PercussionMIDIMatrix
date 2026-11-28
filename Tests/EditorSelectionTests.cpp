#include "../Source/EditorSelection.h"
#include <array>
#include <string>
#include <cstdlib>
#include <iostream>
struct Combo {
    std::array<std::string,32> items{};
    int id=1;
    std::string label;
    int getSelectedId() const { return id>0 && label==items[unsigned(id-1)] ? id : 0; }
    std::string getItemText(int i) const { return items[unsigned(i)]; }
    void changeItemText(int i,const std::string& s) { items[unsigned(i-1)]=s; }
    void setSelectedId(int i,int) { id=i; label=items[unsigned(i-1)]; }
};
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __LINE__ << '\n'; return EXIT_FAILURE; } } while(false)
int main() {
    CHECK(pmm::selectionIndex(0,32)==0);
    CHECK(pmm::selectionIndex(-1,32)==0);
    CHECK(pmm::selectionIndex(33,32)==0);
    CHECK(pmm::selectionIndex(32,32)==31);
    Combo c;
    for(unsigned i=0;i<32;++i) c.items[i]="Group "+std::to_string(i+1);
    for(unsigned i=0;i<32;++i) {
        c.setSelectedId(int(i+1),0);
        auto labels=c.items;
        labels[i]+=" - Congas";
        // Reproduce JUCE 8.0.9: changing the selected menu item alone
        // leaves the label stale and makes getSelectedId return zero.
        c.changeItemText(int(i+1),labels[i]);
        CHECK(c.getSelectedId()==0);
        pmm::refreshGroupLabels(c,i,labels,0);
        CHECK(c.getSelectedId()==int(i+1));
        labels[i]="Group "+std::to_string(i+1);
        pmm::refreshGroupLabels(c,i,labels,0);
        CHECK(c.getSelectedId()==int(i+1));
    }
    std::cout << "PASS: all 32 group rename/delete selections and invalid IDs\n";
}
