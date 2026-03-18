test:Test.cpp base64.cpp
	g++ -o $@ $^ -std=c++17 -I../common -lpthread -lstdc++fs -ljsoncpp -lsqlite3 -L/home/chenyu/bundle -lbundle -levent 
gdb_test:Test.cpp
	g++ -g -o $@ $^ -std=c++17 -I../common -lpthread -lstdc++fs -ljsoncpp -lsqlite3 -L/home/chenyu/bundle -lbundle -levent
.PHONY:clean
clean:
	rm -rf test gdb_test ./deep_storage ./low_storage ./logfile storage.data analysis.db
