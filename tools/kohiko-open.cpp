#include "Applications.h"
#include "NativeDialogs.h"
#include "Xdg.h"

#include <clocale>
#include <iostream>
#include <stdexcept>

using namespace Kohiko;

int main(int argc, char** argv)
{
    std::setlocale(LC_ALL, "");
    Xdg::PrepareDesktop();
    using namespace Applications;
    try
    {
        std::vector<std::string> args(argv + 1, argv + argc);
        const auto operation = args.empty() ? "" : args.front();
        if (operation == "--help" || args.empty())
        {
            std::cout << "Usage: kohiko-open [--] FILE_OR_URI...\n"
                         "       kohiko-open --ask [--] FILE_OR_URI\n"
                         "       kohiko-open --list FILE_OR_URI | --list-type TYPE | --default TYPE\n"
                         "       kohiko-open --with ID [--remember] [--] FILE_OR_URI...\n"
                         "       kohiko-open --set ID TYPE... | --launch ID | --action ID ACTION\n";
            return args.empty();
        }
        if (operation == "--ask")
        {
            size_t start = args.size() > 1 && args[1] == "--" ? 2 : 1;
            if (args.size() != start + 1) throw std::runtime_error("--ask requires one file or URI");
            return OpenWithDialog(args[start]);
        }
        if (operation == "--default" && args.size() == 2)
        {
            auto id = Default(args[1]);
            if (id.empty()) throw std::runtime_error("No default handler for " + args[1]);
            std::cout << id << '\n';
        }
        else if ((operation == "--list" || operation == "--list-type") && args.size() == 2)
        {
            auto type = operation == "--list" ? Identify(args[1]).type : args[1];
            auto list = Compatible(AppIndex::Catalog(true, false), type);
            if (list.empty()) throw std::runtime_error("No installed handler for " + type);
            for (const auto& entry : list)
                std::cout << entry.id << '\t' << entry.name << '\t' << entry.icon << '\n';
        }
        else if (operation == "--set" && args.size() >= 3)
            SetDefault(args[1], {args.begin() + 2, args.end()});
        else if ((operation == "--launch" || operation == "--autostart") && args.size() == 2)
            Launch(args[1], {}, "", operation == "--autostart");
        else if (operation == "--action" && args.size() == 3)
            Launch(args[1], {}, args[2]);
        else
        {
            std::string selected;
            bool remember = false;
            size_t start = 0;
            if (operation == "--with" && args.size() >= 3)
            {
                selected = args[1];
                start = 2;
                if (args[start] == "--remember") { remember = true; ++start; }
            }
            if (start < args.size() && args[start] == "--") ++start;
            else if (start < args.size() && args[start].starts_with("-"))
                throw std::runtime_error("Unknown option, use -- before a filename beginning with '-'");
            std::vector<Target> targets;
            for (size_t i = start; i < args.size(); ++i) targets.push_back(Identify(args[i]));
            Open(targets, selected, remember);
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "kohiko-open: " << error.what() << '\n';
        return 2;
    }
}
