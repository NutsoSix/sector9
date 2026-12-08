#pragma once
#include <juce_data_structures/juce_data_structures.h>

// User preferences: shared by every SECTOR-9 instance, saved in the user's settings folder
// (Windows: %APPDATA%\SECTOR-9\SECTOR-9.settings), never in a project.
class Prefs
{
public:
    static Prefs& get() { static Prefs p; return p; }
    // Tests: read and write this file instead of the user's preferences.
    static void useFile (const juce::File& f) { get().file = std::make_unique<juce::PropertiesFile> (f, get().options()); }

    juce::StringArray crateFolders() const   { juce::StringArray a; a.addTokens (file->getValue ("crates"), "\n", {}); a.removeEmptyStrings(); return a; }
    void setCrateFolders (const juce::StringArray& a) { file->setValue ("crates", a.joinIntoString ("\n")); save(); }
    bool mountCratesOnOpen() const           { return file->getBoolValue ("mountCrates", true); }
    void setMountCratesOnOpen (bool b)       { file->setValue ("mountCrates", b); save(); }
    juce::File printFolder (const juce::File& fallback) const
    {
        const auto p = file->getValue ("printFolder");
        return p.isNotEmpty() ? juce::File (p) : fallback;
    }
    void setPrintFolder (const juce::File& f) { file->setValue ("printFolder", f.getFullPathName()); save(); }
    bool autoAudition() const                { return file->getBoolValue ("autoAudition", false); }     // LIBRARY: play on select
    void setAutoAudition (bool b)            { file->setValue ("autoAudition", b); save(); }
    int startMachine() const                 { return file->getIntValue ("startMachine", -1); }    // -1 = the plugin default
    void setStartMachine (int m)             { file->setValue ("startMachine", m); save(); }
    void reset()                             { file->clear(); save(); }

    // Disk images in the crate folders (and one level of subfolders).
    juce::StringArray crateImages (const juce::StringArray& extensions) const
    {
        juce::StringArray out;
        auto scan = [&] (const juce::File& dir)
        {
            for (auto& f : dir.findChildFiles (juce::File::findFiles, false))
                if (extensions.contains (f.getFileExtension().toLowerCase())) out.add (f.getFullPathName());
        };
        for (auto& folder : crateFolders())
        {
            const juce::File dir (folder);
            scan (dir);
            for (auto& sub : dir.findChildFiles (juce::File::findDirectories, false)) scan (sub);
        }
        return out;
    }

private:
    Prefs() { file = std::make_unique<juce::PropertiesFile> (options()); }
    static juce::PropertiesFile::Options options()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "SECTOR-9";
        o.folderName = "SECTOR-9";
        o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support";
        return o;
    }
    void save() { file->saveIfNeeded(); }
    std::unique_ptr<juce::PropertiesFile> file;
};
