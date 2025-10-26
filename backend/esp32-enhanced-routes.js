const express = require('express');
const router = express.Router();

// Enhanced ESP32 endpoints for sensor data and motor control with ESP-NOW support
class ESP32Controller {
  constructor(db, broadcast) {
    this.db = db;
    this.broadcast = broadcast;
    this.motorStatus = {
      isRunning: false,
      lastHeartbeat: null,
      powerBackup: true
    };
    this.deviceStatus = new Map(); // Track device communication modes
    this.pendingEvents = new Map(); // Store events for offline devices
  }

  // Handle device status updates with sensor data
  handleDeviceStatusUpdate = async (req, res) => {
    const {
      device_id,
      timestamp,
      water_level_cm,
      water_percentage,
      water_volume_l,
      wifi_connected,
      backend_available,
      sump_esp32_available,
      alert_active,
      emergency_stop_active,
      system_healthy,
      uptime_seconds,
      free_heap,
      sensors,
      motor_control
    } = req.body;

    try {
      // Store comprehensive device status with sensor data
      const statusData = {
        device_id,
        timestamp: timestamp ? new Date(timestamp).toISOString() : new Date().toISOString(),
        water_level_cm,
        water_percentage,
        water_volume_l,
        wifi_connected,
        backend_available,
        sump_esp32_available,
        alert_active,
        emergency_stop_active,
        system_healthy,
        uptime_seconds,
        free_heap,
        // Sensor data
        ultrasonic_level: sensors?.ultrasonic_level,
        ultrasonic_percentage: sensors?.ultrasonic_percentage,
        ultrasonic_valid: sensors?.ultrasonic_valid,
        ultrasonic_reliability: sensors?.ultrasonic_reliability,
        fused_level: sensors?.fused_level,
        fused_percentage: sensors?.fused_percentage,
        sensor_reliability: sensors?.sensor_reliability,
        // Motor control data
        last_motor_command: motor_control?.last_command,
        motor_command_time: motor_control?.command_time,
        motor_command_sent: motor_control?.command_sent,
        control_percentage: motor_control?.control_percentage
      };

      // Update device status tracking
      this.deviceStatus.set(device_id, {
        lastSeen: new Date(),
        communicationMode: 'wifi',
        online: true,
        waterLevel: water_percentage,
        systemHealthy: system_healthy,
        uptime: uptime_seconds,
        sensors: sensors?.analog_sensors || {},
        motorControl: motor_control || {}
      });

      // Store in database if it's a significant status update (every 30 seconds or on alerts)
      const shouldStoreInDB = !this.lastStatusUpdate || 
                             (Date.now() - this.lastStatusUpdate) > 30000 || 
                             alert_active || 
                             emergency_stop_active;

      if (shouldStoreInDB) {
        // Insert status update into database
        const { data, error } = await this.db
          .from('device_status')
          .insert(statusData)
          .select()
          .single();

        if (error) {
          console.warn('Failed to store device status in database:', error.message);
        } else {
          console.log(`Device status stored for ${device_id}: ${water_percentage}% water level`);
        }

        this.lastStatusUpdate = Date.now();
      }

      // Broadcast status update to connected clients
      this.broadcast({
        type: 'device_status',
        data: {
          device_id,
          water_percentage,
          system_healthy,
          sensors: sensors || {}, // Send complete sensors object including ultrasonic and analog_sensors
          motor_control: motor_control || {},
          timestamp: new Date()
        }
      });

      res.json({
        success: true,
        message: 'Status update received',
        timestamp: new Date().toISOString()
      });

    } catch (err) {
      console.error('Device status update error:', err);
      res.status(500).json({ error: err.message });
    }
  };

  // Enhanced sensor data handler with dual sensor verification
  handleSensorData = async (req, res) => {
    const {
      tank_type,
      level_percentage,
      level_liters,
      sensor_health,
      esp32_id,
      battery_voltage,
      signal_strength,
      float_switch,
      ultrasonic_valid,
      dual_sensor_agreement,
      motor_running,
      auto_mode,
      communication_mode,
      timestamp
    } = req.body;

    try {
      // Store sensor data with enhanced fields using Supabase
      const sensorData = {
        esp32_id,
        tank_type,
        level_percentage,
        level_liters,
        sensor_health,
        battery_voltage,
        signal_strength,
        float_switch,
        ultrasonic_valid,
        dual_sensor_agreement,
        motor_running,
        auto_mode,
        communication_mode: communication_mode || 'wifi',
        timestamp: timestamp ? new Date(timestamp).toISOString() : new Date().toISOString()
      };

      // Update device status
      this.deviceStatus.set(esp32_id, {
        lastSeen: new Date(),
        communicationMode: communication_mode || 'wifi',
        online: true
      });

      // Insert using Supabase
      const { data, error } = await this.db
        .from('tank_readings')
        .insert(sensorData)
        .select()
        .single();

      if (error) {
        throw new Error(`Database insert failed: ${error.message}`);
      }

      // Enhanced notification logic with dual sensor verification
      await this.handleSmartNotifications(sensorData);

      const reading = {
        id: data.id,
        ...sensorData
      };

      this.broadcast({ type: 'sensor_data', data: reading });

      // Return enhanced motor command with dual sensor consideration
      res.json({
        success: true,
        motor_command: this.getEnhancedMotorCommand(sensorData),
        config_update: await this.getDeviceConfig(esp32_id),
        reading
      });
    } catch (err) {
      console.error('ESP32 sensor data error:', err);
      res.status(500).json({ error: err.message });
    }
  };

  // Smart notification system with dual sensor verification
  handleSmartNotifications = async (sensorData) => {
    const { esp32_id, tank_type, level_percentage, dual_sensor_agreement, float_switch } = sensorData;

    // Only create notifications if dual sensors agree (reduces false positives)
    if (!dual_sensor_agreement) {
      console.log(`Dual sensor disagreement for ${esp32_id}, skipping notifications`);
      return;
    }

    // Critical level notifications
    if (tank_type === 'top_tank') {
      if (level_percentage < 15) {
        await this.createNotification({
          type: 'alarm',
          title: 'Top Tank Critical Low',
          message: `Top tank ${esp32_id} is critically low (${level_percentage}%) - Dual sensor confirmed`,
          severity: 'high',
          esp32_id
        });
      } else if (level_percentage < 25) {
        await this.createNotification({
          type: 'warning',
          title: 'Top Tank Low',
          message: `Top tank ${esp32_id} water level is low (${level_percentage}%)`,
          severity: 'medium',
          esp32_id
        });
      }
    } else if (tank_type === 'sump') {
      if (level_percentage < 10) {
        await this.createNotification({
          type: 'alarm',
          title: 'Sump Tank Critical Low',
          message: `Sump tank ${esp32_id} is critically low (${level_percentage}%) - Dual sensor confirmed`,
          severity: 'high',
          esp32_id
        });
      } else if (level_percentage > 90) {
        await this.createNotification({
          type: 'alarm',
          title: 'Sump Tank Overflow Risk',
          message: `Sump tank ${esp32_id} is at high risk of overflow (${level_percentage}%)`,
          severity: 'high',
          esp32_id
        });
      }
    }
  };

  // Enhanced motor command with dual sensor verification
  getEnhancedMotorCommand = (sensorData) => {
    const { tank_type, level_percentage, dual_sensor_agreement, motor_running } = sensorData;

    // Only issue commands if dual sensors agree
    if (!dual_sensor_agreement) {
      return { command: 'maintain', reason: 'dual_sensor_verification_pending' };
    }

    if (tank_type === 'top_tank') {
      // Enhanced logic for top tank
      if (level_percentage < 20) {
        return { command: 'start', reason: 'auto_fill_critical_low' };
      } else if (level_percentage > 90) {
        return { command: 'stop', reason: 'auto_fill_tank_full' };
      }
    } else if (tank_type === 'sump') {
      // Enhanced logic for sump tank
      if (level_percentage < 15) {
        return { command: 'stop', reason: 'sump_critical_low' };
      } else if (level_percentage > 95) {
        return { command: 'stop', reason: 'sump_overflow_protection' };
      }
    }

    return { command: 'maintain', reason: 'normal_operation' };
  };

  // Handle ESP-NOW messages (direct device-to-device)
  handleESPNowMessage = async (req, res) => {
    const { esp32_id, message_type, payload, timestamp } = req.body;

    try {
      // Store ESP-NOW message for processing
      const espNowData = {
        esp32_id,
        message_type,
        payload,
        communication_mode: 'esp_now',
        timestamp: timestamp ? new Date(timestamp) : new Date()
      };

      await this.db.collection('esp_now_messages').insertOne(espNowData);

      // Process different ESP-NOW message types
      switch (message_type) {
        case 'emergency_stop':
          await this.handleEmergencyStop(esp32_id, payload);
          break;
        case 'manual_override':
          await this.handleManualOverride(esp32_id, payload);
          break;
        case 'config_request':
          // Send configuration update via ESP-NOW
          break;
      }

      // Update device status
      this.deviceStatus.set(esp32_id, {
        lastSeen: new Date(),
        communicationMode: 'esp_now',
        online: true
      });

      res.json({ success: true, acknowledged: true });
    } catch (err) {
      res.status(500).json({ error: err.message });
    }
  };

  // Handle emergency stop from ESP-NOW
  handleEmergencyStop = async (esp32_id, payload) => {
    await this.createNotification({
      type: 'alarm',
      title: 'Emergency Stop Activated',
      message: `Emergency stop activated on ${esp32_id}: ${payload.reason}`,
      severity: 'high',
      esp32_id
    });

    // Broadcast emergency stop to all connected clients
    this.broadcast({
      type: 'emergency_stop',
      data: { esp32_id, reason: payload.reason, timestamp: new Date() }
    });
  };

  // Handle manual override from ESP-NOW
  handleManualOverride = async (esp32_id, payload) => {
    await this.createNotification({
      type: 'info',
      title: 'Manual Override',
      message: `Manual override activated on ${esp32_id}: ${payload.action}`,
      severity: 'medium',
      esp32_id
    });

    this.broadcast({
      type: 'manual_override',
      data: { esp32_id, action: payload.action, timestamp: new Date() }
    });
  };

  // Get device-specific configuration
  getDeviceConfig = async (esp32_id) => {
    try {
      const config = await this.db.collection('device_config').findOne({ esp32_id });
      return config || {
        alarm_volume: 80,
        alarm_timeout: 30000,
        auto_start_level: 30,
        auto_stop_level: 85
      };
    } catch (err) {
      console.error('Error getting device config:', err);
      return null;
    }
  };

  // Update device configuration
  updateDeviceConfig = async (req, res) => {
    const { esp32_id, config } = req.body;

    try {
      await this.db.collection('device_config').updateOne(
        { esp32_id },
        { $set: { ...config, last_updated: new Date() } },
        { upsert: true }
      );

      // Broadcast config update to device
      this.broadcast({
        type: 'config_update',
        data: { esp32_id, config }
      });

      res.json({ success: true });
    } catch (err) {
      res.status(500).json({ error: err.message });
    }
  };

  // Sync stored events from offline devices
  syncDeviceEvents = async (req, res) => {
    const { esp32_id, events } = req.body;

    try {
      const syncedEvents = [];

      for (const event of events) {
        const eventData = {
          esp32_id,
          ...event,
          synced_at: new Date(),
          communication_mode: 'sync'
        };

        await this.db.collection('device_events').insertOne(eventData);
        syncedEvents.push(eventData);
      }

      res.json({ success: true, synced_count: syncedEvents.length });
    } catch (err) {
      res.status(500).json({ error: err.message });
    }
  };

  // Enhanced heartbeat with communication mode tracking
  handleHeartbeat = async (req, res) => {
    const {
      esp32_id,
      status,
      level_percentage,
      level_liters,
      motor_running,
      motor_command,
      alert_active,
      uptime_seconds,
      free_heap,
      wifi_rssi,
      timestamp,
      battery_level,
      wifi_strength,
      uptime,
      communication_mode,
      motor_status,
      auto_mode
    } = req.body;

    try {
      // Update device status
      this.deviceStatus.set(esp32_id, {
        lastSeen: new Date(),
        communicationMode: communication_mode || 'wifi',
        online: true,
        motorStatus: motor_status || motor_running,
        autoMode: auto_mode,
        status: status || 'alive',
        freeHeap: free_heap,
        wifiRSSI: wifi_rssi
      });

      // Store comprehensive heartbeat data using Supabase
      const heartbeatData = {
        esp32_id,
        status: status || 'alive',
        level_percentage,
        level_liters,
        motor_running: motor_running || motor_status,
        motor_command,
        alert_active,
        uptime_seconds: uptime_seconds || uptime,
        free_heap,
        wifi_rssi: wifi_rssi || wifi_strength,
        battery_level,
        communication_mode: communication_mode || 'wifi',
        auto_mode,
        timestamp: timestamp ? new Date(timestamp).toISOString() : new Date().toISOString()
      };

      // Insert using Supabase
      const { error } = await this.db
        .from('system_status')
        .insert(heartbeatData);

      if (error) {
        console.warn(`Heartbeat storage failed: ${error.message}`);
        // Continue processing even if storage fails
      }

      // Broadcast enhanced heartbeat to all clients
      this.broadcast({
        type: 'heartbeat',
        data: {
          esp32_id,
          status: 'alive',
          level_percentage,
          motor_running: motor_running || motor_status,
          uptime_seconds: uptime_seconds || uptime,
          free_heap,
          wifi_rssi: wifi_rssi || wifi_strength,
          timestamp: heartbeatData.timestamp
        }
      });

      // Return success with any pending commands
      const deviceConfig = await this.getDeviceConfig(esp32_id);
      res.json({
        success: true,
        status: 'ok',
        server_time: new Date().toISOString(),
        config: deviceConfig,
        commands: this.getPendingCommands(esp32_id)
      });

    } catch (err) {
      console.error('ESP32 heartbeat error:', err);
      // Always return success for heartbeat to prevent ESP32 panic
      res.json({
        success: true,
        status: 'ok',
        server_time: new Date().toISOString(),
        error: 'heartbeat_processing_error'
      });
    }
  };

  // Get pending commands for a device
  getPendingCommands = (esp32_id) => {
    const pending = this.pendingEvents.get(esp32_id) || [];
    this.pendingEvents.delete(esp32_id); // Clear after retrieval
    return pending;
  };

  // Handle panic mode reports from ESP32
  handlePanic = async (req, res) => {
    const {
      device_id,
      panic_reason,
      uptime_seconds,
      free_heap,
      level_percentage,
      motor_running,
      sump_connected
    } = req.body;

    try {
      // Store panic event
      const panicData = {
        esp32_id: device_id,
        panic_reason,
        uptime_seconds,
        free_heap,
        level_percentage,
        motor_running,
        sump_connected,
        timestamp: new Date(),
        event_type: 'panic_mode'
      };

      await this.db.collection('system_events').insertOne(panicData);

      // Create high priority notification
      await this.createNotification({
        type: 'alarm',
        title: 'ESP32 Panic Mode Activated',
        message: `Device ${device_id} entered panic mode: ${panic_reason}`,
        severity: 'critical',
        esp32_id: device_id
      });

      // Update device status to panic mode
      this.deviceStatus.set(device_id, {
        lastSeen: new Date(),
        online: false,
        status: 'panic',
        panicReason: panic_reason
      });

      // Broadcast panic alert to all clients
      this.broadcast({
        type: 'panic_alert',
        data: {
          esp32_id: device_id,
          panic_reason,
          timestamp: new Date(),
          level_percentage,
          motor_running
        }
      });

      console.log(`🚨 PANIC MODE: ${device_id} - ${panic_reason}`);

      res.json({
        success: true,
        acknowledged: true,
        server_time: new Date().toISOString()
      });
    } catch (err) {
      console.error('Error handling panic:', err);
      res.status(500).json({ error: err.message });
    }
  };

  // Handle scheduled restart reports from ESP32
  handleScheduledRestart = async (req, res) => {
    const {
      device_id,
      restart_type,
      uptime_seconds
    } = req.body;

    try {
      // Store scheduled restart event
      const restartData = {
        esp32_id: device_id,
        restart_type,
        uptime_seconds,
        timestamp: new Date(),
        event_type: 'scheduled_restart'
      };

      await this.db.collection('system_events').insertOne(restartData);

      // Create informational notification
      await this.createNotification({
        type: 'info',
        title: 'Scheduled System Restart',
        message: `Device ${device_id} performing ${restart_type} (Uptime: ${Math.round(uptime_seconds/60)} minutes)`,
        severity: 'low',
        esp32_id: device_id
      });

      // Update device status
      this.deviceStatus.set(device_id, {
        lastSeen: new Date(),
        online: false,
        status: 'restarting',
        restartReason: restart_type
      });

      // Broadcast restart notification
      this.broadcast({
        type: 'device_restart',
        data: {
          esp32_id: device_id,
          restart_type,
          uptime_seconds,
          timestamp: new Date()
        }
      });

      console.log(`🔄 SCHEDULED RESTART: ${device_id} - ${restart_type} (Uptime: ${Math.round(uptime_seconds/60)}m)`);

      res.json({
        success: true,
        acknowledged: true,
        server_time: new Date().toISOString()
      });
    } catch (err) {
      console.error('Error handling scheduled restart:', err);
      res.status(500).json({ error: err.message });
    }
  };

  // ESP32 ping endpoint for connectivity testing
  handlePing = async (req, res) => {
    const deviceId = req.headers['x-device-id'];

    try {
      // Update device status
      if (deviceId) {
        this.deviceStatus.set(deviceId, {
          lastSeen: new Date(),
          online: true,
          status: 'ping'
        });
      }

      res.json({
        success: true,
        pong: 'alive',
        server_time: new Date().toISOString(),
        device_id: deviceId
      });
    } catch (err) {
      res.status(500).json({ error: err.message });
    }
  };

  // Get device status for monitoring
  getDeviceStatus = async (req, res) => {
    try {
      const devices = Array.from(this.deviceStatus.entries()).map(([esp32_id, status]) => ({
        esp32_id,
        ...status
      }));

      res.json({ success: true, devices });
    } catch (err) {
      res.status(500).json({ error: err.message });
    }
  };

  // Create notification for system events
  createNotification = async (notificationData) => {
    try {
      const notification = {
        ...notificationData,
        timestamp: new Date(),
        read: false
      };

      await this.db.collection('notifications').insertOne(notification);

      // Broadcast notification to connected clients
      this.broadcast({
        type: 'notification',
        data: notification
      });

      console.log(`Notification created: ${notification.title}`);
    } catch (err) {
      console.error('Error creating notification:', err);
    }
  };
}

module.exports = ESP32Controller;
