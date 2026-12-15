#include <Arduino.h>
#include "mqtt_client.h"
#include "mqtt_interface.h"
#include "../../utils/helpers.h"
#include "../../../config/config.h"
#include "../../core/application.h"

MqttClient::CONNECTION_STATUS MqttClient::getStatus()
{
    if (WiFi.status() != WL_CONNECTED)
        return MqttClient::CONNECTION_STATUS::WIFI_DISCONNECTED;
    else if (!this->client.connected())
        return MqttClient::CONNECTION_STATUS::MQTT_CLIENT_DISCONNECTED;

    return MqttClient::CONNECTION_STATUS::CONNECTED;
}

MqttClient::MqttClient() : MqttInterface(*this), wifiClient(), client(wifiClient), credentials()
{
    sendQueue = xQueueCreate(send_queue_len, sizeof(MqttMsg *));
}

MqttClient::MqttClient(const ConnectionCredentials &credentials) : MqttInterface(*this), wifiClient(), client(wifiClient), credentials(credentials)
{
    sendQueue = xQueueCreate(send_queue_len, sizeof(MqttMsg *));
}

MqttClient::~MqttClient()
{
}

void MqttClient::pushMessage(MqttMsg &msg)
{
    MqttMsg *msg_clone = new MqttMsg(msg.addTopicToken(credentials.deviceId));
    xQueueSend(sendQueue, &msg_clone, 0);
}

void MqttClient::reconnect()
{
    Serial.print(("Connect Wifi:" + credentials.ssid + " " + credentials.password).c_str());
    WiFi.mode(WIFI_STA);
    WiFi.begin(credentials.ssid.c_str(), credentials.password.c_str());

    int attempts = 0;
    const int maxAttempts = 40; // 20 seconds timeout (40 * 500ms)

    while (WiFi.status() != WL_CONNECTED && attempts < maxAttempts)
    {
        delay(500);
        Serial.print(".");
        attempts++;

        if (attempts % 10 == 0) // Update GUI every 5 seconds
        {
            Application::inst().getGui().addMessage({"WiFi", MessageType::INFO, "Connecting to WiFi\n" + credentials.ssid, 1000});
        }
    }

    if (WiFi.status() == WL_CONNECTED)
    {
        Serial.println("\nWiFi connected");
        Serial.println(WiFi.localIP());
    }
    else
    {
        Serial.println("\nWiFi connection failed!");
        return; // Exit without attempting MQTT connection
    }

    vTaskDelay(1000 / portTICK_PERIOD_MS);

    Serial.print(("Connecting MQTT:\n " + credentials.mqtt_server + "\n " + credentials.mqtt_user + "\n " + credentials.mqtt_password + "\n " + std::to_string(credentials.mqtt_port)).c_str());

    client.setServer(credentials.mqtt_server.c_str(), credentials.mqtt_port);
    // subcribe to all

    client.setCallback([this](char *topic, byte *payload, unsigned int length)
                       { this->receiveCallback(topic, payload, length); });

    while (!client.connected())
    {
        client.connect(credentials.deviceId.c_str(), credentials.mqtt_user.c_str(), credentials.mqtt_password.c_str());
        delay(500);
        Serial.print(".");
        // to gui
        Application::inst().getGui().addMessage({"MQTT-Connect", MessageType::INFO, "Connecting to MQTT\n" + credentials.mqtt_server, 1000});
    }
    Serial.println("MQTT connected");

    client.subscribe((credentials.deviceId + "/#").c_str());
}

void MqttClient::loop()
{
    if (getStatus() != CONNECTION_STATUS::CONNECTED)
        reconnect();
    //
    MqttMsg *currentMessage;
    while (xQueueReceive(sendQueue, &currentMessage, 0) == pdTRUE)
    {
        currentMessage->publish(client);

        delete currentMessage;
    }

    client.loop();
}

void MqttClient::receiveCallback(char *topic, byte *message, unsigned int length)
{
    std::string messageTemp;

    for (int i = 0; i < length; i++)
    {
        // Serial.print((char)message[i]);
        messageTemp += (char)message[i];
    }

    MqttMsg msg(topic, messageTemp);

    Application::inst().getGui().addMessage({msg.getTopic(), MessageType::INFO, msg.getTopic() + " - " + msg.getPayload(), 2000});
    //  todo: improve message rooting by custom mqtt topic callback manager

    // only one component can process the message

    this->processMessage(msg);
}
