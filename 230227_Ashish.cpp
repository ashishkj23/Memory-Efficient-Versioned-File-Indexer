// ============================================================

//  CS253 Assignment 1 – Memory-Efficient Versioned File Indexer
//
//  NAME: Naman Mohan Singh
//  ROLL NUMBER: 230678
// ============================================================
//  Used Codechef Compiler for formatting the code.
//  Added comments for explaining code blocks and for future reference.

//  Compile:
//      g++ -std=c++17 -O2 -o analyzer rollnumber_firstname.cpp
//
//  Usage examples:
//      ./analyzer --file test_logs.txt --version v1 --buffer 512 \
//                 --query word --word error
//      ./analyzer --tets_logs.txt --version v1 --buffer 512 \
//                 --query top  --top 10
//      ./analyzer --file1 test_logs.txt --version1 v1 \
//                 --file2 verbose_logs.txt --version2 v2 --buffer 512 \
//                 --query diff --word error
// ============================================================

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <queue>
#include <algorithm>
#include <stdexcept>
#include <memory>
#include <chrono>
#include <cassert>
#include <functional>
#include <cctype>
using namespace std;

// ============================================================
//  §1  SELF DEFINED TEMPLATE  –  template helper
// ============================================================

/// FrequencyMap<K> uses an unordered_map<K, uint64_t>.
///  demonstrates the "user-defined template" requirement.
/// The template parameter K is the key type (always  string here,
/// but the template keeps the design generic).
template <typename K>
class FrequencyMap {
public:
    /// Increment the count for key by delta .
    void increment(const K& key, uint64_t delta = 1) {
        data_[key] += delta;
    }

    /// Return count for key, or 0 if absent.
    uint64_t get(const K& key) const {
        auto it = data_.find(key);
        return (it != data_.end()) ? it->second : 0ULL;
    }

    /// Read-only access to the underlying map.
    const  unordered_map<K, uint64_t>& raw() const { return data_; }

     size_t size() const { return data_.size(); }

private:
     unordered_map<K, uint64_t> data_;
};

// ============================================================
//  §2  BufferedReader
//      Reads a file in fixed-size chunks.  Never keeps more
//      than one buffer-worth of raw bytes in memory as required fpr the assignment.
// ============================================================

class BufferedReader {
public:
    /// buffer_kb must be in [256, 1024].
    explicit BufferedReader( size_t buffer_kb) {
        if (buffer_kb < 256 || buffer_kb > 1024) {
            throw  invalid_argument(
                "Buffer size must be between 256 KB and 1024 KB. Got: "
                +  to_string(buffer_kb) + " KB");
        }
        buf_size_ = buffer_kb * 1024;
        // Allocate exactly one fixed buffer – this never growss.
        buffer_.resize(buf_size_);
    }

    /// Open a file for reading.  Throws  runtime_error on failure.
    void open(const  string& path) {
        file_.close();          // close any previously opened file
        file_.open(path,  ios::binary);
        if (!file_.is_open()) {
            throw  runtime_error("Cannot open file: " + path);
        }
        leftover_.clear();      // reset leftover from previous file
        eof_ = false;
    }

    /// Read the next chunk into the internal buffer.
    /// Returns the number of bytes available (0 at EOF after flush).
    ///
    /// CROSS-BOUNDARY TOKEN HANDLING:
    ///   Any partial token at the END of the previous buffer was saved in
    ///   leftover_.  Before reading fresh bytes from disk, we copy leftover_
    ///   to the beginning of buffer_ so the tokenizer sees a seamless stream.
     size_t readChunk() {
        if (eof_ && leftover_.empty()) return 0;

         size_t prefix = leftover_.size();
        // Copy leftover bytes to start of buffer.
        if (prefix > 0) {
             copy(leftover_.begin(), leftover_.end(), buffer_.begin());
            leftover_.clear();
        }

        // Fill remaining buffer space from file.
         size_t toRead = buf_size_ - prefix;
        if (!eof_) {
            file_.read(buffer_.data() + prefix,
                       static_cast< streamsize>(toRead));
             size_t bytesRead = static_cast< size_t>(file_.gcount());
            if (bytesRead < toRead) {
                eof_ = true;
            }
            return prefix + bytesRead;
        }
        return prefix;   // eof already; return what's left in leftover
    }

    /// After tokenizing a chunk the caller finds a partial token at the
    /// end.  It hands those bytes back to BufferedReader to add i.e prepend next time.
    void saveLeftover(const  string& partial) {
        leftover_ = partial;
    }

    bool isEof() const { return eof_ && leftover_.empty(); }

    
    const  vector<char>& buffer() const { return buffer_; }

     size_t bufferSizeKB() const { return buf_size_ / 1024; }

private:
     size_t         buf_size_ = 0;
     vector<char>   buffer_;        
     ifstream       file_;
     string         leftover_;      //this has partial token saved across chunks
    bool                eof_ = false;
};

// ============================================================
//  §3  Tokenizer Code
//      Demonstrates: inheritance, virtual functions, polymorphism.
// ============================================================

/// Abstract base class – defines the contract for tokenizers.
class Tokenizer {
public:
    virtual ~Tokenizer() = default;

    /// Tokenize [begin, begin+len) and populate `tokens`.
    /// Returns the partial token at the end (may be empty).
    virtual  string tokenize(const char* begin,
                                  size_t len,
                                  vector< string>& tokens) = 0;

    /// Normalize a token (virtual so derived classes can override).
    virtual  string normalize(const  string& token) const {
         string out;
        out.reserve(token.size());
        for (char c : token) {
            out.push_back(static_cast<char>( tolower(
                static_cast<unsigned char>(c))));
        }
        return out;
    }

    // ---------- function overloading (requirement for assignment) ----------
    
    /// Overload 1: tokenize a  string directly 
     string tokenize(const  string& text,
                          vector< string>& tokens) {
        return tokenize(text.data(), text.size(), tokens);
    }

    /// Overload 2: tokenize a complete in-memory string; flushes trailing token.
     vector< string> tokenize(const  string& text) {
         vector< string> tokens;
         string lo = tokenize(text.data(), text.size(), tokens);
        if (!lo.empty()) tokens.push_back(lo);
        return tokens;
    }
};

/// AlphanumericTokenizer: tokens are [A-Za-z0-9]+ sequences.
/// This is the primary tokenizer used for the asssignment.
class AlphanumericTokenizer : public Tokenizer {
public:
    using Tokenizer::tokenize;   // bring in basee-class overloads
    /// Scan [begin, begin+len).
    /// Any incomplette token at the end is returned as the leftover.
     string tokenize(const char* begin,
                          size_t len,
                          vector< string>& tokens) override {
         string current;   // accumulates chars of current token
        const char* end = begin + len;

        for (const char* p = begin; p != end; ++p) {
            unsigned char uc = static_cast<unsigned char>(*p);
            if ( isalnum(uc)) {
                current.push_back(*p);
            } else {
                if (!current.empty()) {
                    tokens.push_back(normalize(current));
                    current.clear();
                }
            }
        }
        // `current` holds any partial token at the end of the buffer.
        // We Do NOT push it – we return it so it can be prepended next time.
        return current;
    }
};



// ============================================================
//  §4  VersionedIndexer
//      Builds and holds the word-frequency index for one version.
// ============================================================

class VersionedIndexer {
public:
    explicit VersionedIndexer( string version_name)
        : version_name_( move(version_name)) {}

    /// Build the index by reading `path` through `reader` using `tokenizer`.
   
    void buildIndex(const  string& path,
                    BufferedReader& reader,
                    Tokenizer& tokenizer) {
        reader.open(path);
         vector< string> tokens;
        tokens.reserve(4096);   // pre-allocate token vector; reused each chunk

        while (true) {
             size_t len = reader.readChunk();
            if (len == 0) break;

            tokens.clear();
            // Tokenize this chunk.
            // The tokenizer scans [buf, buf+len) and returns any partial token
            // that trails the buffer boundary.
             string leftover = tokenizer.tokenize(
                reader.buffer().data(), len, tokens);

            // Save the partial token so BufferedReader prepends it next round.
            reader.saveLeftover(leftover);

            // Add each complete token to our frequency map.
            for (const auto& tok : tokens) {
                freq_.increment(tok);
            }

            if (reader.isEof()) break;
        }
    }

    /// Return frequency of word in this version.
    uint64_t frequency(const  string& word) const {
        // Normalize query word before checking.
         string lower;
        lower.reserve(word.size());
        for (char c : word) {
            lower.push_back(static_cast<char>(
                 tolower(static_cast<unsigned char>(c))));
        }
        return freq_.get(lower);
    }

    /// Return top-K words sorted by frequency descending.
    /// Useing a min-heap of size K for O(N log K) complexity.
     vector< pair< string, uint64_t>> topK( size_t k) const {
        using P =  pair< string, uint64_t>;

        // Min-heap: smallest frequency at top so we can evict cheaply.
        auto cmp = [](const P& a, const P& b) {
            return a.second > b.second; 
        };
         priority_queue<P,  vector<P>, decltype(cmp)> heap(cmp);

        for (const auto& kv : freq_.raw()) {
            heap.push({kv.first, kv.second});
            if (heap.size() > k) {
                heap.pop();  
            }
        }

        
         vector<P> result;
        result.reserve(heap.size());
        while (!heap.empty()) {
            result.push_back(heap.top());
            heap.pop();
        }
         sort(result.begin(), result.end(),
                  [](const P& a, const P& b) {
                      return a.second > b.second;
                  });
        return result;
    }

    const  string& versionName() const { return version_name_; }
     size_t uniqueWordCount() const    { return freq_.size(); }

private:
     string version_name_;
    FrequencyMap< string> freq_;
};


// ============================================================
// §5  QueryProcessor classes
//      Demonstrates inheritance, polymorphism and runtime dispatch for different query types.
// ============================================================

class QueryProcessor {
public:
    virtual ~QueryProcessor() = default;
    
    virtual void execute() = 0;
};

// Word query processor: gives frequency of `word`.
class WordQueryProcessor : public QueryProcessor {
public:
    WordQueryProcessor(VersionedIndexer &&indexer,   string word, size_t buffer_kb)
        : indexer_(  move(indexer)), word_(  move(word)), buffer_kb_(buffer_kb) {}

    void execute() override {
        uint64_t freq = indexer_.frequency(word_);
       
        cout << "Version: " << indexer_.versionName() << "\n";
  
        cout << "Frequency: " << freq << "\n";
        
    }

private:
    VersionedIndexer indexer_;
      string word_;
    size_t buffer_kb_;
};

/// Top-K query: print the K most frequent words.
class TopKQueryProcessor : public QueryProcessor {
public:
    TopKQueryProcessor(VersionedIndexer &&indexer, int k, size_t buffer_kb)
        : indexer_(  move(indexer)), k_(k), buffer_kb_(buffer_kb) {}

    void execute() override {
        auto topk = indexer_.topK(static_cast<size_t>(k_));
    
        cout << "Top " << k_ << " words in version " << indexer_.versionName() << ":\n";
        
        for (size_t i = 0; i < topk.size(); ++i) {
            cout << i + 1 << ". " << topk[i].first << " : " << topk[i].second << "\n";
        }
        
    }

private:
    VersionedIndexer indexer_;
    int k_;
    size_t buffer_kb_;
};

// Diff query processor: freq(v2) - freq(v1) for `word`.
class DiffQueryProcessor : public QueryProcessor {
public:
    DiffQueryProcessor(VersionedIndexer &&v1, VersionedIndexer &&v2,   string word, size_t buffer_kb)
        : v1_(  move(v1)), v2_(  move(v2)), word_(  move(word)), buffer_kb_(buffer_kb) {}

    void execute() override {
        long long diff = static_cast<long long>(v2_.frequency(word_))
                       - static_cast<long long>(v1_.frequency(word_));
        
        cout << "Version1: " << v1_.versionName() << "\n";
        cout << "Version2: " << v2_.versionName() << "\n";
        
        cout << "Difference (v2 - v1): " << diff << "\n";
        
    }

private:
    VersionedIndexer v1_;
    VersionedIndexer v2_;
      string word_;
    size_t buffer_kb_;
};
// ============================================================
//  §6  Command-line argument parser 
// ============================================================

class ArgParser {
public:
    explicit ArgParser(int argc, char* argv[]) {
        
         vector<string> args(argv + 1, argv + argc);
        for (size_t i = 0; i < args.size(); ++i) {
            if (args[i].rfind("--", 0) == 0 && i + 1 < args.size()) {
                map_[args[i].substr(2)] = args[i + 1];
                ++i;
            }
        }
    }

    bool has(const  string& key) const {
        return map_.count(key) != 0;
    }

     string get(const  string& key,
                    const  string& def = "") const {
        auto it = map_.find(key);
        return (it != map_.end()) ? it->second : def;
    }

    int getInt(const  string& key, int def = 0) const {
        auto it = map_.find(key);
        if (it == map_.end()) return def;
        try { return  stoi(it->second); }
        catch (...) {
            throw  invalid_argument(
                "Expected integer for --" + key + ", got: " + it->second);
        }
    }

private:
     unordered_map< string,  string> map_;
};


// ============================================================
//  §7  main()
//  demonstrates: polymorphic query dispatch, timing, and error handling.
// ============================================================

int main(int argc, char* argv[]) {
    // ---- start timer ----
    auto t_start =    chrono::high_resolution_clock::now();

    try {
        // ---- parse arguments ----
        if (argc < 2) {
            throw    invalid_argument(
                "No arguments provided. Use --query, --file/--file1/--file2, "
                "--version/--version1/--version2, --buffer, etc.");
        }

        ArgParser args(argc, argv);

        // Validate and read buffer size.
        int bufKB = args.getInt("buffer", -1);
        if (bufKB < 256 || bufKB > 1024) {
            throw    invalid_argument(
                "--buffer must be between 256 and 1024 KB. Got: "
                +    to_string(bufKB));
        }

          string queryType = args.get("query");
        if (queryType != "word" && queryType != "diff" && queryType != "top") {
            throw    invalid_argument(
                "--query must be one of: word, diff, top. Got: " + queryType);
        }

       
        
        // We Use polymorphism: pointer to base class, actual object is Alphanumeric.
          unique_ptr<Tokenizer> tokenizer =   make_unique<AlphanumericTokenizer>();

        
          unique_ptr<QueryProcessor> processor;

        if (queryType == "word") {
            // Require --file, --version, --word
              string file    = args.get("file");
              string version = args.get("version");
              string word    = args.get("word");
            if (file.empty() || version.empty() || word.empty()) {
                throw    invalid_argument(
                    "Word query requires --file, --version, --word.");
            }

            VersionedIndexer idx(version);
            BufferedReader reader(static_cast<size_t>(bufKB));
            // Build the index using tokenizer (virtual dispatch inside buildIndex)
            idx.buildIndex(file, reader, *tokenizer);

            // Create processor that owns the built indexer
            processor =   make_unique<WordQueryProcessor>(  move(idx), word, bufKB);

        } else if (queryType == "diff") {
            // Require --file1, --version1, --file2, --version2, --word
              string file1 = args.get("file1");
              string ver1  = args.get("version1");
              string file2 = args.get("file2");
              string ver2  = args.get("version2");
              string word  = args.get("word");
            if (file1.empty() || ver1.empty() ||
                file2.empty() || ver2.empty() || word.empty()) {
                throw    invalid_argument(
                    "Diff query requires --file1, --version1, --file2, "
                    "--version2, --word.");
            }

            VersionedIndexer idx1(ver1), idx2(ver2);

            // i use separate BufferedReader instances for each file to avoid interfering state
            BufferedReader reader1(static_cast<size_t>(bufKB));
            idx1.buildIndex(file1, reader1, *tokenizer);

            BufferedReader reader2(static_cast<size_t>(bufKB));
            idx2.buildIndex(file2, reader2, *tokenizer);

            processor =   make_unique<DiffQueryProcessor>(  move(idx1),   move(idx2), word, bufKB);

        } else { // top
            // Require --file, --version, --top
              string file    = args.get("file");
              string version = args.get("version");
            int k               = args.getInt("top", -1);
            if (file.empty() || version.empty() || k <= 0) {
                throw    invalid_argument(
                    "Top query requires --file, --version, --top <k>.");
            }

            VersionedIndexer idx(version);
            BufferedReader reader(static_cast<size_t>(bufKB));
            idx.buildIndex(file, reader, *tokenizer);

            processor =   make_unique<TopKQueryProcessor>(  move(idx), k, bufKB);
        }

        
        processor->execute();

       
        auto t_end =    chrono::high_resolution_clock::now();
        double elapsed =    chrono::duration<double>(t_end - t_start).count();

          cout << "\nBuffer Size      : " << bufKB << " KB\n";
          cout << "Execution time   : " << elapsed << " seconds\n";

    } catch (const    exception& e) {
          cerr << "\n[ERROR] " << e.what() << "\n";
        return 1;
    }

    return 0;
}

// ============================================================
//  END OF ASSIGNMENT CODE 
//  USED CODECHEF COMPILER FOR FORMATTING THE CODE.
// ============================================================
