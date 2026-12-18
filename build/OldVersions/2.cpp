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
    unordered_map<string, string> &database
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
        return simpleString("OK");
    }
            
    // For GET Command
    else if(command == "GET"){

        if (args.size() != 2){
            return errorResponse("ERR usage: GET key");
        }
        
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
        
        return integerResponse(database.erase(args[1]));
    }

    // For EXISTS Command
    else if(command == "EXISTS"){

        if (args.size() != 2){
            return errorResponse("ERR usage: EXISTS key");
        }
        
        return integerResponse(database.count(args[1]));
    }

    else{
        return errorResponse("ERR unknown command");
    }
}


void handleClient(
    int clientSocket,
    unordered_map<string, string> &database,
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
                    send(clientSocket, response.c_str(), response.size(), 0);
                    
                    pending.clear();
                    break;
                }

                string response;

                {
                    lock_guard<mutex> lock(dbMutex);
                    response = executeCommand(args, database);
                }
                
                send(clientSocket, response.c_str(), response.size(), 0);
                
                // Remove processed command
                pending.erase(0, pos);
            }
            
            }
            else if (bytesReceived == 0) {
                cout << "Client disconnected\n";
                break;
            }
            else {
                cout << "Receive failed\n";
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

    // intitializing mutex
    mutex dbMutex;


    while(true){

        
        // Adding accept to serverSocket
        int clientSocket = accept(serverSocket, nullptr, nullptr);

        
        if (clientSocket == -1) {
            cout << "Accept failed\n";
            return 1;
        }
        
        cout << "Client connected!\n";

        
        thread cliendThread(
            handleClient,
            clientSocket,
            ref(database),
            ref(dbMutex)
        );

        cliendThread.detach();

    }


    return 0;
}