#include <iostream>
#include <sys/socket.h>
#include <netinet/in.h>
#include <string>
#include <sstream>
#include <unordered_map>
#include <vector>
#include <unistd.h>

#include <mutex>

#include <thread>
#include <functional>

#include <chrono>
#include <cerrno>

using namespace std;

// ---------------------Response-Encoder----------------------

string simpleString(string value){
    return "+" + value + "\r\n";
}

string errorResponse(string value){
    return "-" + value + "\r\n";
}

string integerResponse(int value){
    return ":" + to_string(value) + "\r\n";
}

string bulkString(string value){
    return "$" + to_string(value.size()) + "\r\n" + value + "\r\n";
}

string nullBulkString(){
    return "$-1\r\n";
}

// -----------------------------------------------------------

bool sendAll(int clientSocket, const string& response) {

    size_t totalSent = 0;

    while (totalSent < response.size()) {

        ssize_t sent = send(
            clientSocket,
            response.c_str() + totalSent,
            response.size() - totalSent,
            MSG_NOSIGNAL
        );

        if (sent < 0) {
            if (errno == EINTR)
                continue;

            return false;
        }

        if (sent == 0)
            return false;

        totalSent += sent;
    }

    return true;
}

// -----------------------------------------------------------

void activeExpiration(
    unordered_map<string, string> &database,
    unordered_map<string, chrono::steady_clock::time_point> &expiration,
    mutex &dbMutex
){
    while(true){
        this_thread::sleep_for(chrono::seconds(1));

        auto now = chrono::steady_clock::now();

        lock_guard<mutex> lock(dbMutex);

        for(auto it = expiration.begin(); it != expiration.end();){

            if(now >= it->second){
                database.erase(it->first);
                it = expiration.erase(it);
            }

            else{
                ++it;
            }
        }
    }
}


// Creating an expiration helper
bool expireIfNeeded(
    string key,
    unordered_map<string, string> &database,
    unordered_map<string, chrono::steady_clock::time_point> &expiration 
){
    auto it = expiration.find(key);

    if(it != expiration.end() &&
        chrono::steady_clock::now() >= it->second){
        
        database.erase(key);
        expiration.erase(it);
        
        return true;
    }

    return false;
}



// -----------------------------------------------------------

enum class ParseStatus {
    OK,
    INCOMPLETE,
    ERROR
};

ParseStatus decodeRESP(
    const string& input,
    size_t& pos,
    vector<string>& args
) {
    size_t cursor = pos;
    vector<string> decodingArgs;

    // Read array header
    size_t end = input.find("\r\n", cursor);

    if (end == string::npos)
        return ParseStatus::INCOMPLETE;

    if (cursor >= input.size() || input[cursor] != '*')
        return ParseStatus::ERROR;

    int count;

    try {
        count = stoi(input.substr(cursor + 1, end - cursor - 1));
    }
    catch (...) {
        return ParseStatus::ERROR;
    }

    if (count < 0 || count > 1024)
        return ParseStatus::ERROR;

    cursor = end + 2;

    // Read each bulk string
    for (int i = 0; i < count; i++) {

        if (cursor >= input.size())
            return ParseStatus::INCOMPLETE;

        if (input[cursor] != '$')
            return ParseStatus::ERROR;

        end = input.find("\r\n", cursor);

        if (end == string::npos)
            return ParseStatus::INCOMPLETE;

        int len;

        try {
            len = stoi(input.substr(cursor + 1, end - cursor - 1));
        }
        catch (...) {
            return ParseStatus::ERROR;
        }

        if (len < 0 || len > 1024 * 1024)
            return ParseStatus::ERROR;

        cursor = end + 2;

        // Check whether complete bulk string has arrived
        if (input.size() - cursor < static_cast<size_t>(len) + 2)
            return ParseStatus::INCOMPLETE;

        // Extract exactly len bytes
        decodingArgs.push_back(input.substr(cursor, len));

        cursor += len;

        // Validate ending CRLF
        if (input.compare(cursor, 2, "\r\n") != 0)
            return ParseStatus::ERROR;

        cursor += 2;
    }

    // Update original variables only after successful decoding
    pos = cursor;
    args = decodingArgs;

    return ParseStatus::OK;
}


// -----------------------------------------------------------

string executeCommand(
    vector<string> &args,
    unordered_map<string, string> &database,
    unordered_map<string, chrono::steady_clock::time_point> &expiration
){

    if(args.empty()){
        return errorResponse("ERR empty command");
    }

    string command = args[0];

    // For SET Command
    if(command == "SET"){

        if(args.size() != 3){
            return errorResponse("ERR usage: SET key value");
        }

        database[args[1]] = args[2];
        // response = "OK\n";

        // Remove any previous expiration when overwriting a key
        expiration.erase(args[1]);

        return simpleString("OK");
    }
            
    // For GET Command
    else if(command == "GET"){

        if (args.size() != 2){
            return errorResponse("ERR usage: GET key");
        }

        // handling of key is expired
        expireIfNeeded(args[1], database, expiration);
        
        auto it = database.find(args[1]);

        if(it != database.end())
            return bulkString(it->second);
        
        return nullBulkString();
    }

    // For DEL Command
    else if(command == "DEL"){

        if (args.size() != 2){
            return errorResponse("ERR usage: DEL key");
        }

        expireIfNeeded(args[1], database, expiration);
        
        int deleted = database.erase(args[1]);
        expiration.erase(args[1]);

        return integerResponse(deleted);
    }

    // For EXISTS Command
    else if(command == "EXISTS"){

        if (args.size() != 2){
            return errorResponse("ERR usage: EXISTS key");
        }

        // handling of key is expired
        expireIfNeeded(args[1], database, expiration);
        
        return integerResponse(database.count(args[1]));
    }

    else if(command == "EXPIRE"){
        if(args.size() != 3)
            return errorResponse("ERR usage: EXPIRE key seconds");

        expireIfNeeded(args[1], database, expiration);

        if(database.find(args[1]) == database.end())
            return integerResponse(0);

        int seconds;
        
        size_t pos;
        try {
            // The problem is that stoi("10abc") accepts 10. Fixed below.
            seconds = stoi(args[2], &pos);

            if(pos != args[2].size())
                return errorResponse("ERR invalid expiration time");
        }
        catch(...){
            return errorResponse("ERR invalid expiration time");
        }

        expiration[args[1]] = 
            chrono::steady_clock::now() + chrono::seconds(seconds);
        
        return integerResponse(1);
    
    }
    else if(command == "TTL"){
        if (args.size() != 2)
            return errorResponse("ERR usage: TTL key");

        expireIfNeeded(args[1], database, expiration);

        if (database.find(args[1]) == database.end())
            return integerResponse(-2);

        auto it = expiration.find(args[1]);

        if (it == expiration.end())
            return integerResponse(-1);

        auto remaining = chrono::duration_cast<chrono::seconds>(
            it->second - chrono::steady_clock::now()
        ).count();

        return integerResponse(remaining);
    }

    else{
        return errorResponse("ERR unknown command");
    }
}



void handleClient(
    int clientSocket,
    unordered_map<string, string> &database,
    unordered_map<string, chrono::steady_clock::time_point>& expiration,
    mutex &dbMutex
){

        
        // recieving the data from client into buffer
        
        string pending;
        while(true){
            
            char buffer[1024];
            
            
            ssize_t bytesReceived = recv(
                clientSocket,
                buffer,
                sizeof(buffer) - 1,
                0
            );
            
            if (bytesReceived > 0) {
                
                // cout << "Received: " << bytesReceived << " bytes\n";
                // cout << "Received: " << buffer << " bytes\n";
                
                // Store recieved bytes
                pending.append(buffer, bytesReceived);
                
                // Process complete commands 
                while(!pending.empty()){
                    
                    size_t pos = 0;
                    vector<string> args;
                    
                    ParseStatus status = decodeRESP(pending, pos, args);
                    
                    if (status == ParseStatus::INCOMPLETE)
                    break;
                
                
                if (status == ParseStatus::ERROR) {
                    
                    string response = errorResponse("ERR invalid RESP format");

                    // send(clientSocket, response.c_str(), response.size(), 0);
                    if (!sendAll(clientSocket, response))
                        break;
                    
                    pending.clear();
                    break;
                }

                string response;

                {
                    lock_guard<mutex> lock(dbMutex);
                    response = executeCommand(args, database, expiration);
                }
                
                // send(clientSocket, response.c_str(), response.size(), 0);
                if (!sendAll(clientSocket, response))
                    break;
                
                // Remove processed command
                pending.erase(0, pos);
            }
            
            }
            else if (bytesReceived == 0) {
                cout << "Client disconnected\n";
                break;
            }
            else {
                // cout << "Receive failed\n";
                if(errno == EINTR)
                    continue;

                perror("recv");
                break;
            }
            
        }

        close(clientSocket);
        cout << "Client socket closed\n";

}

int main(){

    //Creating the SocketServer
    int serverSocket = socket(AF_INET, SOCK_STREAM, 0);

    if(serverSocket == -1){
        cout<<"Socket creation failed\n";
        return 1;
    }

    cout<<"Socket creation successfull! \n";


    // Enable socket address reuse

    int opt = 1;

    setsockopt(
        serverSocket,
        SOL_SOCKET,
        SO_REUSEADDR,
        &opt,
        sizeof(opt)
    );

    
    // Adding the IPv4 structure, Port, IP Address into a value
    sockaddr_in serverAddress{};

    serverAddress.sin_family = AF_INET;          // IPv4
    serverAddress.sin_port = htons(6379);        // Port
    serverAddress.sin_addr.s_addr = INADDR_ANY;  // IP Address


    // Binding the sockerServer with that value
    if (bind(serverSocket, 
            (struct sockaddr*)&serverAddress,
            sizeof(serverAddress)) == -1) {

        cout << "Binding failed\n";
        return 1;               
    }                       

    cout << "Socket bound successfully!\n";


    // Adding listen to serverSocket
    if(listen(serverSocket, 5) == -1){
        cout<<"Listen failed\n";
        return -1;
    }

    cout<<"Server is listening!\n";

    // Creating a map for storing and accessing values
    unordered_map<string, string> database;

    // It stores the expiration deadline for each key.
    unordered_map<string, chrono::steady_clock::time_point> expiration;

    
    // Reserving unordered_map capacity
    database.reserve(10000);
    expiration.reserve(10000);

    // intitializing mutex
    mutex dbMutex;


    // Active expiration
    thread cleanupThread(
        activeExpiration,
        ref(database),
        ref(expiration),
        ref(dbMutex)
    );
    cleanupThread.detach();


    while(true){

        
        // Adding accept to serverSocket
        int clientSocket = accept(serverSocket, nullptr, nullptr);

        
        if (clientSocket == -1) {

            if (errno == EINTR)
                continue;

            perror("accept");
            continue;
        }
        
        cout << "Client connected!\n";

        
        thread cliendThread(
            handleClient,
            clientSocket,
            ref(database),
            ref(expiration),
            ref(dbMutex)
        );

        cliendThread.detach();

    }

    return 0;
}